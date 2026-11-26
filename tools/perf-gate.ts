import { spawnSync } from 'node:child_process'
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { availableParallelism, loadavg, release, tmpdir, totalmem, type } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const NATIVE_BUILD = join(ROOT, 'native', 'build')
const BENCH = join(NATIVE_BUILD, 'editor-bench')
const DEFAULT_BASELINE = join(ROOT, 'native', 'bench', 'baseline.json')
const DEFAULT_ITERATIONS = 11
const MAX_LOAD_PER_CORE = 1

interface CaseRun {
  readonly name: string
  readonly n: number
  readonly digest: string | null
  readonly median_ms?: number
  readonly min_ms?: number
  readonly max_ms?: number
  readonly load1_start: number | null
}

interface BenchRun {
  readonly args: readonly string[]
  readonly threads: number
  readonly cores: number
  readonly loadavg_start: readonly number[] | null
  readonly loadavg_end: readonly number[] | null
  readonly cases: readonly CaseRun[]
}

interface Machine {
  readonly cpu: string
  readonly cores: number
  readonly perfCores: number | null
  readonly memoryBytes: number
  readonly os: string
  readonly buildType: string
}

interface BaselineCase {
  readonly median_ms: number | null
  readonly min_ms: number | null
  readonly max_ms: number | null
  readonly n: number
  readonly digest: string | null
  readonly tolerance: number
}

interface Baseline {
  readonly schema: 1
  readonly recorded: string
  readonly commit: string
  readonly machine: Machine
  readonly iterations: number
  readonly threads: number
  readonly loadavg: { readonly start: readonly number[] | null; readonly end: readonly number[] | null }
  readonly cases: Readonly<Record<string, BaselineCase>>
}

type Verdict = 'ok' | 'slower' | 'faster' | 'output changed' | 'missing' | 'not in baseline'

interface Row {
  readonly name: string
  readonly verdict: Verdict
  readonly base: BaselineCase | null
  readonly now: CaseRun | null
}

function usage(): never {
  console.error('usage: bun tools/perf-gate.ts [--update [--iterations N]] [--baseline path] [--keep run.json]')
  process.exit(2)
}

function parseArgs(argv: readonly string[]): { update: boolean; iterations: number | null; baseline: string; keep: string | null } {
  let update = false
  let iterations: number | null = null
  let baseline = DEFAULT_BASELINE
  let keep: string | null = null
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i]
    const next = (): string => argv[++i] ?? usage()
    if (a === '--update') update = true
    else if (a === '--iterations') iterations = Number(next())
    else if (a === '--baseline') baseline = next()
    else if (a === '--keep') keep = next()
    else usage()
  }
  if (iterations !== null && (!Number.isInteger(iterations) || iterations < 3)) usage()
  if (iterations !== null && !update) {
    console.error('perf gate: --iterations only applies with --update; a comparison uses the baseline\'s iteration count')
    process.exit(2)
  }
  return { update, iterations, baseline, keep }
}

function run(cmd: string, args: readonly string[]): string {
  const r = spawnSync(cmd, args, { encoding: 'utf8' })
  return r.status === 0 ? r.stdout.trim() : ''
}

function machine(): Machine {
  const darwin = process.platform === 'darwin'
  const cpuInfo = existsSync('/proc/cpuinfo') ? readFileSync('/proc/cpuinfo', 'utf8') : ''
  const cpu = darwin ? run('sysctl', ['-n', 'machdep.cpu.brand_string']) : (/model name\s*:\s*(.*)/.exec(cpuInfo)?.[1] ?? 'unknown')
  const perf = darwin ? Number(run('sysctl', ['-n', 'hw.perflevel0.physicalcpu'])) : NaN
  const os = darwin ? `macOS ${run('sw_vers', ['-productVersion'])}` : `${type()} ${release()}`
  const cache = join(NATIVE_BUILD, 'CMakeCache.txt')
  const buildType = existsSync(cache) ? (/^CMAKE_BUILD_TYPE:\w+=(.*)$/m.exec(readFileSync(cache, 'utf8'))?.[1] ?? '') : ''
  return { cpu, cores: availableParallelism(), perfCores: Number.isFinite(perf) && perf > 0 ? perf : null, memoryBytes: totalmem(), os, buildType }
}

function commit(): string {
  const head = run('git', ['-C', ROOT, 'rev-parse', '--short=12', 'HEAD']) || 'unknown'
  const dirty = run('git', ['-C', ROOT, 'status', '--porcelain', '--untracked-files=no']) !== ''
  return dirty ? `${head}-dirty` : head
}

function perCore(load: readonly number[] | null, cores: number): number {
  return load && load.length > 0 ? (load[0] ?? 0) / cores : Infinity
}

function loadText(load: readonly number[] | null, cores: number): string {
  if (!load) return 'load unknown'
  return `load ${load.map((v) => v.toFixed(2)).join(' ')} on ${cores} cores (${perCore(load, cores).toFixed(2)} per core)`
}

function build(): void {
  if (!existsSync(NATIVE_BUILD)) {
    console.error(`perf gate: ${NATIVE_BUILD} does not exist; run tools/build-native.sh first`)
    process.exit(2)
  }
  const env = { ...process.env, PATH: `/opt/homebrew/bin:${process.env.PATH ?? ''}` }
  const r = spawnSync('cmake', ['--build', NATIVE_BUILD, '--target', 'editor-bench'], { stdio: 'inherit', env })
  if (r.status !== 0) {
    console.error('perf gate: building editor-bench failed')
    process.exit(2)
  }
}

function bench(iterations: number, keep: string | null): BenchRun {
  const dir = mkdtempSync(join(tmpdir(), 'perf-gate-'))
  const out = join(dir, 'run.json')
  try {
    const r = spawnSync(BENCH, ['--gate', '--iterations', String(iterations), '--json', out], { stdio: ['ignore', 'inherit', 'inherit'] })
    if (r.status !== 0) {
      console.error(`perf gate: editor-bench --gate exited with ${r.status ?? r.signal}`)
      process.exit(2)
    }
    const text = readFileSync(out, 'utf8')
    if (keep) writeFileSync(keep, text)
    return JSON.parse(text) as BenchRun
  } finally {
    rmSync(dir, { recursive: true, force: true })
  }
}

function defaultTolerance(median: number): number {
  if (median < 1) return 1
  if (median < 5) return 0.5
  return 0.3
}

function refuseUnderLoad(load: readonly number[] | null, cores: number, when: string): void {
  if (perCore(load, cores) <= MAX_LOAD_PER_CORE) return
  console.error(`perf gate: not updating the baseline: ${when} the ${loadText(load, cores)}, above ${MAX_LOAD_PER_CORE} per core.`)
  console.error('A baseline taken while other work competes for the cores records inflated times and lets later regressions through.')
  console.error('Wait until the machine is quiet (sysctl -n vm.loadavg) and run bun run perf --update again.')
  process.exit(3)
}

function update(path: string, iterations: number, keep: string | null): void {
  const m = machine()
  refuseUnderLoad(loadavg(), m.cores, 'before the run')
  const result = bench(iterations, keep)
  refuseUnderLoad(result.loadavg_start, result.cores, 'at the start of the run')
  refuseUnderLoad(result.loadavg_end, result.cores, 'at the end of the run')
  const old: Baseline | null = existsSync(path) ? (JSON.parse(readFileSync(path, 'utf8')) as Baseline) : null
  const cases: Record<string, BaselineCase> = {}
  for (const c of result.cases) {
    cases[c.name] = {
      median_ms: c.median_ms ?? null,
      min_ms: c.min_ms ?? null,
      max_ms: c.max_ms ?? null,
      n: c.n,
      digest: c.digest,
      tolerance: old?.cases[c.name]?.tolerance ?? defaultTolerance(c.median_ms ?? 0),
    }
  }
  const baseline: Baseline = {
    schema: 1,
    recorded: new Date().toISOString(),
    commit: commit(),
    machine: m,
    iterations,
    threads: result.threads,
    loadavg: { start: result.loadavg_start, end: result.loadavg_end },
    cases,
  }
  writeFileSync(path, `${JSON.stringify(baseline, null, 2)}\n`)
  console.log(`perf gate: wrote ${Object.keys(cases).length} cases to ${path} (${baseline.commit}, ${loadText(result.loadavg_start, result.cores)})`)
}

function judge(base: BaselineCase, now: CaseRun): Verdict {
  if (base.digest !== now.digest) return 'output changed'
  if (base.median_ms === null || base.min_ms === null || now.median_ms === undefined || now.min_ms === undefined) return 'ok'
  const limit = 1 + base.tolerance
  if (now.median_ms > base.median_ms * limit && now.min_ms > base.min_ms * limit) return 'slower'
  if (now.median_ms * limit < base.median_ms && now.min_ms * limit < base.min_ms) return 'faster'
  return 'ok'
}

function compare(baseline: Baseline, result: BenchRun): Row[] {
  const byName = new Map(result.cases.map((c) => [c.name, c]))
  const rows: Row[] = []
  for (const [name, base] of Object.entries(baseline.cases)) {
    const now = byName.get(name) ?? null
    rows.push({ name, base, now, verdict: now ? judge(base, now) : 'missing' })
  }
  for (const c of result.cases) if (!(c.name in baseline.cases)) rows.push({ name: c.name, base: null, now: c, verdict: 'not in baseline' })
  return rows
}

function ms(v: number | null | undefined): string {
  if (v === null || v === undefined) return '-'
  return v < 10 ? v.toFixed(2) : v.toFixed(1)
}

function print(rows: readonly Row[]): void {
  const width = Math.max(...rows.map((r) => r.name.length))
  console.log(`${'case'.padEnd(width)}  ${'base med'.padStart(9)} ${'now med'.padStart(9)} ${'ratio'.padStart(6)} ${'min ratio'.padStart(9)} ${'tol'.padStart(5)}  verdict`)
  for (const r of rows) {
    const ratio = (a: number | null | undefined, b: number | null | undefined): string => (a && b ? (a / b).toFixed(2) : '-')
    const tol = r.base ? `${Math.round(r.base.tolerance * 100)}%` : '-'
    console.log(
      `${r.name.padEnd(width)}  ${ms(r.base?.median_ms).padStart(9)} ${ms(r.now?.median_ms).padStart(9)} ${ratio(r.now?.median_ms, r.base?.median_ms).padStart(6)} ` +
        `${ratio(r.now?.min_ms, r.base?.min_ms).padStart(9)} ${tol.padStart(5)}  ${r.verdict}`,
    )
  }
}

function sameMachine(a: Machine, b: Machine): string | null {
  if (a.cpu !== b.cpu || a.cores !== b.cores) return `baseline machine ${a.cpu} (${a.cores} cores), this machine ${b.cpu} (${b.cores} cores)`
  if (a.buildType !== b.buildType) return `baseline build type ${a.buildType}, native/build is ${b.buildType}`
  return null
}

function gate(path: string, keep: string | null): void {
  if (!existsSync(path)) {
    console.error(`perf gate: no baseline at ${path}; record one with bun run perf --update`)
    process.exit(2)
  }
  const baseline = JSON.parse(readFileSync(path, 'utf8')) as Baseline
  const m = machine()
  const mismatch = sameMachine(baseline.machine, m)
  console.log(`perf gate: baseline ${baseline.commit} recorded ${baseline.recorded}, ${loadText(baseline.loadavg.start, baseline.machine.cores)}`)
  let result = bench(baseline.iterations, keep)
  let rows = compare(baseline, result)
  const slow = rows.filter((r) => r.verdict === 'slower').map((r) => r.name)
  if (slow.length > 0 && !mismatch) {
    console.log(`perf gate: ${slow.length} case(s) slower than tolerance (${slow.join(', ')}); running the suite once more to rule out a load spike`)
    const again = compare(baseline, (result = bench(baseline.iterations, keep)))
    const second = new Map(again.map((r) => [r.name, r]))
    rows = rows.map((r) => (r.verdict === 'slower' && second.get(r.name)?.verdict !== 'slower' ? (second.get(r.name) ?? r) : r))
  }
  print(rows)
  const compared = rows.filter((r) => r.base && r.now).length
  const failed = rows.filter((r) => r.verdict !== 'ok' && r.verdict !== 'faster')
  console.log(`perf gate: ${compared} of ${Object.keys(baseline.cases).length} baseline cases compared; run ${loadText(result.loadavg_start, result.cores)} at start, ${loadText(result.loadavg_end, result.cores)} at end`)
  if (Math.max(perCore(result.loadavg_start, result.cores), perCore(result.loadavg_end, result.cores)) > MAX_LOAD_PER_CORE) console.log('perf gate: the machine was busy during the run, so a "slower" verdict may be load rather than code')
  const faster = rows.filter((r) => r.verdict === 'faster').length
  if (faster > 0) console.log(`perf gate: ${faster} case(s) faster than tolerance; record the gain with bun run perf --update on a quiet machine`)
  if (mismatch) {
    console.log(`perf gate: FAIL: timings are not comparable: ${mismatch}; record a baseline for this machine with --update (output digests above were still checked)`)
    process.exit(1)
  }
  if (compared === 0) {
    console.log('perf gate: FAIL: compared 0 cases')
    process.exit(1)
  }
  if (failed.length > 0) {
    console.log(`perf gate: FAIL: ${failed.map((r) => `${r.name} (${r.verdict})`).join('; ')}`)
    process.exit(1)
  }
  console.log('perf gate: PASS')
}

const args = parseArgs(process.argv.slice(2))
build()
if (args.update) update(args.baseline, args.iterations ?? DEFAULT_ITERATIONS, args.keep)
else gate(args.baseline, args.keep)

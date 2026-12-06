import { spawn, spawnSync } from 'node:child_process'
import { existsSync } from 'node:fs'
import { homedir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const BUN = process.execPath
const NATIVE_BUILD = join(ROOT, 'native', 'build')
const PLATFORM = `${process.platform}-${process.arch}`
const noNative = process.argv.includes('--no-native')
const noCorpus = process.argv.includes('--no-corpus')

interface Counts {
  readonly suite: string
  readonly registered: number
  readonly run: number
  readonly skipped: number
  readonly failed: number
  readonly notes: readonly string[]
}

interface Step {
  readonly name: string
  readonly native?: boolean
  readonly commands: readonly (readonly string[])[]
  readonly missing?: () => string | null
  readonly counts?: (output: string) => Counts | null
}

type Status = 'ok' | 'FAILED' | 'not run' | 'skipped'

const PSD_CORPUS = process.env.PSD_CORPUS ?? join(homedir(), '.cache', 'dopame', 'psd-tools-96eb134')
const PSD_VENV = join(homedir(), '.cache', 'dopame', 'psd-venv', 'bin', 'python')
const PSD_PYTHON = process.env.PSD_PYTHON ?? (existsSync(PSD_VENV) ? PSD_VENV : 'python3')

function psdOracleMissing(): string | null {
  if (!existsSync(PSD_CORPUS)) return `no PSD corpus at ${PSD_CORPUS} (set PSD_CORPUS; files listed in tools/psd-corpus.sha256)`
  const probe = spawnSync(PSD_PYTHON, ['-c', 'import numpy, psd_tools'], { stdio: 'ignore' })
  if (probe.error || probe.status !== 0) return `${PSD_PYTHON} cannot import psd_tools and numpy (set PSD_PYTHON)`
  return null
}

function count(text: string, pattern: RegExp): number {
  const m = pattern.exec(text)
  return m ? Number(m[1]) : 0
}

function bunCounts(output: string): Counts | null {
  const ran = /Ran (\d+) tests? across (\d+) files?/.exec(output)
  if (!ran) return null
  const pass = count(output, /^\s*(\d+) pass$/m)
  const fail = count(output, /^\s*(\d+) fail$/m)
  const skip = count(output, /^\s*(\d+) skip$/m)
  const todo = count(output, /^\s*(\d+) todo$/m)
  const notes = [...output.matchAll(/^\((skip|todo)\) (.*?)(?: \[[\d.]+m?s\])?$/gm)].map((m) => `${m[1]}: ${m[2]}`)
  return { suite: `page and backend (bun test, ${ran[2]} files)`, registered: pass + fail + skip + todo, run: pass + fail, skipped: skip + todo, failed: fail, notes }
}

function nativeCounts(output: string): Counts | null {
  const m = /editor_tests summary: platform (\S+), registered (\d+), run (\d+), skipped (\d+), failed (\d+), records (\d+)/.exec(output)
  if (!m) return null
  const notes = [
    ...[...output.matchAll(/^skipped: (.*)$/gm)].map((x) => `skipped: ${x[1]}`),
    ...[...output.matchAll(/^failed: (.*)$/gm)].map((x) => `failed: ${x[1]}`),
    ...[...output.matchAll(/^ {2}record: (.*)$/gm)].map((x) => `recorded, not gated: ${x[1]}`),
  ]
  if (m[1] !== PLATFORM) notes.push(`editor_tests reports platform ${m[1]}`)
  return { suite: 'native (editor_tests)', registered: Number(m[2]), run: Number(m[3]), skipped: Number(m[4]), failed: Number(m[5]), notes }
}

function deliveryCounts(output: string): Counts | null {
  const m = /psd delivery: (\d+) files, [\d.]+ s; checks pass (\d+), fail (\d+), missing (\d+); verified (\d+), regressions (\d+), other changes (\d+)/.exec(output)
  if (!m) return null
  const files = Number(m[1])
  const notes = [
    `${m[2]} checks pass (${m[5]} verified), ${m[3]} fail, ${m[4]} not measured`,
    ...[...output.matchAll(/^psd delivery: (known failures by task|missing by reason): (.*)$/gm)].map((x) => `${x[1]}: ${x[2]}`),
  ]
  return { suite: 'PSD corpus (psd-delivery.py files)', registered: files, run: files, skipped: 0, failed: Number(m[6]) + Number(m[7]), notes }
}

const STEPS: readonly Step[] = [
  {
    name: 'typecheck (tsc --noEmit; the backend core again without Node types)',
    commands: [
      [join(ROOT, 'node_modules', '.bin', 'tsc'), '--noEmit', '-p', ROOT],
      [join(ROOT, 'node_modules', '.bin', 'tsc'), '--noEmit', '-p', join(ROOT, 'tools', 'tsconfig.backend-core.json')],
    ],
  },
  { name: 'page and backend layers (tools/check-layers.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-layers.ts')]] },
  { name: 'repo rules (tools/check-rules.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-rules.ts')]] },
  { name: 'native JSON boundary (tools/check-native-json.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-native-json.ts')]] },
  { name: 'native mutable state (tools/check-native-state.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-native-state.ts')]] },
  { name: 'dead exports (tools/check-exports.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-exports.ts')]] },
  { name: 'design tokens (tools/check-tokens.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-tokens.ts')]] },
  {
    name: 'page and backend unit tests (bun test --isolate)',
    commands: [[BUN, 'test', '--isolate', './apps/editor-ui/src', './apps/editor-backend']],
    counts: bunCounts,
  },
  {
    name: 'native build and editor_tests',
    native: true,
    commands: [
      ['cmake', '--build', NATIVE_BUILD],
      [join(NATIVE_BUILD, 'editor_tests')],
    ],
    counts: nativeCounts,
  },
  { name: 'docs source paths (tools/check-docs.ts)', commands: [[BUN, join(ROOT, 'tools', 'check-docs.ts')]] },
  { name: 'op table and precision matrix against the worker (tools/check-ops.ts)', native: true, commands: [[BUN, join(ROOT, 'tools', 'check-ops.ts')]] },
  {
    name: 'PSD corpus per-file delivery checks (tools/psd-delivery.py)',
    native: true,
    missing: psdOracleMissing,
    commands: [[PSD_PYTHON, join(ROOT, 'tools', 'psd-delivery.py'), join(NATIVE_BUILD, 'editor-worker'), '--corpus', PSD_CORPUS]],
    counts: deliveryCounts,
  },
]

const env = { ...process.env, PATH: `/opt/homebrew/bin:${process.env.PATH ?? ''}` }

function run(cmd: string, args: readonly string[]): Promise<{ ok: boolean; why: string; output: string }> {
  return new Promise((resolve) => {
    let output = ''
    const child = spawn(cmd, args, { cwd: ROOT, env, stdio: ['inherit', 'pipe', 'pipe'] })
    child.stdout.on('data', (chunk: Buffer) => {
      output += chunk.toString()
      process.stdout.write(chunk)
    })
    child.stderr.on('data', (chunk: Buffer) => {
      output += chunk.toString()
      process.stderr.write(chunk)
    })
    child.on('error', (error) => resolve({ ok: false, why: String(error), output }))
    child.on('close', (code, signal) => resolve({ ok: code === 0, why: signal ? `signal ${signal}` : `exit code ${code}`, output }))
  })
}

const status: Status[] = STEPS.map(() => 'not run')
const reasons: string[] = STEPS.map(() => '')
const tallies: Counts[] = []

function summary(): void {
  console.log(`\ncheck summary on ${PLATFORM}`)
  for (const [i, step] of STEPS.entries()) {
    console.log(`  [${i + 1}/${STEPS.length}] ${status[i]!.padEnd(7)} ${step.name}${reasons[i] ? ` (${reasons[i]})` : ''}`)
  }
  if (tallies.length === 0) return
  console.log(`  ${'tests'.padEnd(42)} ${'registered'.padStart(10)} ${'run'.padStart(6)} ${'skipped'.padStart(8)} ${'failed'.padStart(7)}`)
  for (const t of tallies) {
    console.log(`  ${t.suite.padEnd(42)} ${String(t.registered).padStart(10)} ${String(t.run).padStart(6)} ${String(t.skipped).padStart(8)} ${String(t.failed).padStart(7)}`)
    for (const note of t.notes) console.log(`    ${note}`)
  }
}

const t0 = performance.now()
for (const [i, step] of STEPS.entries()) {
  const label = `[${i + 1}/${STEPS.length}] ${step.name}`
  if (step.native && !existsSync(NATIVE_BUILD)) {
    if (noNative) {
      status[i] = 'skipped'
      reasons[i] = `--no-native and ${NATIVE_BUILD} does not exist`
      console.log(`${label}: SKIPPED (${reasons[i]}; this run does not count as a full pass)`)
      continue
    }
    status[i] = 'FAILED'
    reasons[i] = `${NATIVE_BUILD} does not exist`
    console.error(`${label}: FAILED: ${NATIVE_BUILD} does not exist; run tools/build-native.sh first, or pass --no-native to skip the native steps`)
    summary()
    process.exit(1)
  }
  const why = step.missing?.()
  if (why) {
    if (noCorpus) {
      status[i] = 'skipped'
      reasons[i] = `--no-corpus: ${why}`
      console.log(`${label}: SKIPPED (${reasons[i]}; this run does not count as a full pass)`)
      continue
    }
    status[i] = 'FAILED'
    reasons[i] = why
    console.error(`${label}: FAILED: ${why}; a missing corpus is not a pass (pass --no-corpus for a partial run that does not count as a full pass)`)
    summary()
    process.exit(1)
  }
  console.log(`${label}`)
  const started = performance.now()
  let output = ''
  for (const [cmd, ...args] of step.commands) {
    const result = await run(cmd!, args)
    output += result.output
    if (!result.ok) {
      status[i] = 'FAILED'
      reasons[i] = `\`${[cmd, ...args].join(' ')}\` ended with ${result.why}`
      const counted = step.counts?.(output)
      if (counted) tallies.push(counted)
      console.error(`\ncheck FAILED at step ${i + 1}/${STEPS.length} (${step.name}): ${reasons[i]}`)
      summary()
      process.exit(1)
    }
  }
  if (step.counts) {
    const counted = step.counts(output)
    if (!counted || counted.run === 0) {
      status[i] = 'FAILED'
      reasons[i] = counted ? 'no tests ran' : 'the test counts could not be read from the output'
      console.error(`\ncheck FAILED at step ${i + 1}/${STEPS.length} (${step.name}): ${reasons[i]}`)
      summary()
      process.exit(1)
    }
    tallies.push(counted)
    if (counted.skipped > 0) {
      const allowed = noCorpus && counted.notes.filter((n) => n.startsWith('skipped: ')).every((n) => n.includes('PSD corpus'))
      if (!allowed) {
        status[i] = 'FAILED'
        reasons[i] = `${counted.skipped} test(s) skipped; a skipped test is not a pass`
        console.error(`\ncheck FAILED at step ${i + 1}/${STEPS.length} (${step.name}): ${reasons[i]}`)
        summary()
        process.exit(1)
      }
      status[i] = 'skipped'
      reasons[i] = `--no-corpus: ${counted.skipped} test(s) skipped`
    }
  }
  if (status[i] === 'not run') status[i] = 'ok'
  console.log(`${label}: ${status[i]} (${((performance.now() - started) / 1000).toFixed(1)} s)`)
}

summary()
const total = ((performance.now() - t0) / 1000).toFixed(1)
const partial = status.filter((s) => s === 'skipped').length
if (partial > 0) {
  console.log(`check: NOT a full pass: ${partial} step(s) skipped (${total} s); the rest passed, run the full gate before committing`)
  process.exit(2)
}
console.log(`check: all ${STEPS.length} steps passed (${total} s)`)

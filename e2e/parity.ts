import { spawnSync } from 'node:child_process'
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const CLI = process.env.ACDEV_CLI ?? join(ROOT, '..', 'build', 'acdev-next')
const WEB = 'dopame-ps'
const LIMIT = 1

interface Options {
  readonly session: string
  readonly cases: string | null
  readonly budgets: readonly string[]
  readonly out: string
  readonly only: readonly string[]
}

interface CaseFile {
  readonly name: string
  readonly file: string
  readonly width: number
  readonly height: number
}

interface Golden {
  readonly pixels: number
  readonly maxDiff: number
  readonly over1: number
  readonly worst: unknown
  readonly composite: string
}

type Json = Record<string, unknown>
type Pass = 'open' | 'revisit'

interface Result {
  readonly budget: string
  readonly pass: Pass
  readonly name: string
  readonly golden: Golden | null
  readonly pagesStreamed: number
  readonly evicted: number
  readonly ms: number
  readonly problem: string | null
  readonly shot: string
}

interface ConsoleLine {
  readonly seq: number
  readonly level: string
  readonly text: string
}

function parseArgs(argv: readonly string[]): Options {
  let session = process.env.ACDEV_SESSION ?? ''
  let cases: string | null = null
  let budgets = ['default', '16']
  let out = join(tmpdir(), 'parity')
  let only: string[] = []
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i]
    const next = (): string => {
      const v = argv[++i]
      if (v === undefined) usage()
      return v
    }
    if (a === '--session') session = next()
    else if (a === '--cases') cases = next()
    else if (a === '--budgets') budgets = next().split(',')
    else if (a === '--out') out = next()
    else if (a === '--only') only = next().split(',')
    else usage()
  }
  if (!session) usage()
  return { session, cases, budgets, out, only }
}

function usage(): never {
  console.error('usage: bun e2e/parity.ts --session <acdev dev pid> [--cases dir] [--budgets default,16] [--only name,...] [--out dir]')
  console.error('Needs a running acdev-next dev of this repo; ACDEV_SESSION may replace --session, ACDEV_CLI the runtime path.')
  process.exit(2)
}

const opts = parseArgs(process.argv.slice(2))

function cli(cmd: string, ...args: string[]): string {
  const r = spawnSync(CLI, [cmd, '--session', opts.session, ...args], { encoding: 'utf8', maxBuffer: 64 << 20 })
  if (r.status !== 0) throw new Error(`acdev ${cmd} failed: ${r.stderr.trim()}`)
  return r.stdout
}

function page<T>(expr: string): T {
  return JSON.parse(cli('eval', WEB, expr)) as T
}

function press(key: string, ...mods: string[]): void {
  const events = [
    ...mods.map((m) => ({ type: 'keydown', key: m })),
    { type: 'keydown', key },
    { type: 'keyup', key },
    ...[...mods].reverse().map((m) => ({ type: 'keyup', key: m })),
  ]
  cli('input', WEB, JSON.stringify(events))
}

const sleep = (ms: number): Promise<void> => new Promise((resolve) => setTimeout(resolve, ms))

async function until<T>(what: string, timeoutMs: number, probe: () => T | null): Promise<T> {
  const t0 = Date.now()
  for (;;) {
    let got: T | null = null
    try {
      got = probe()
    } catch {
      got = null
    }
    if (got !== null) return got
    if (Date.now() - t0 > timeoutMs) throw new Error(`timed out after ${timeoutMs} ms waiting for ${what}`)
    await sleep(250)
  }
}

function consoleLines(since: number | null): ConsoleLine[] {
  const out: ConsoleLine[] = []
  for (const line of cli('console', '--web', WEB, ...(since === null ? [] : ['--since', String(since)])).split('\n')) {
    const m = /^\s*(\d+)\s+(\w+)\s+\S+\s+(.*)$/.exec(line)
    if (m) out.push({ seq: Number(m[1]), level: m[2]!, text: m[3]! })
  }
  return out
}

function lastSeq(): number {
  const lines = consoleLines(null)
  return lines.length > 0 ? lines[lines.length - 1]!.seq : 0
}

function textOnPage(text: string): boolean {
  return page<boolean>(`[...document.querySelectorAll('*')].some((e) => e.childElementCount === 0 && e.textContent.trim() === ${JSON.stringify(text)})`)
}

async function dismissRecover(): Promise<void> {
  for (let i = 0; i < 10 && textOnPage('Recover Documents'); i++) {
    press('Escape')
    await sleep(400)
  }
}

function query(budget: string): string {
  return budget === 'default' ? '?perf' : `?perf&budget=${budget}`
}

async function load(budget: string): Promise<number> {
  const q = query(budget)
  const from = lastSeq()
  page<number>(`(location.search = ${JSON.stringify(q)}, 1)`)
  const mib = await until(`the page to reload with ${q}`, 60_000, () => {
    if (page<string>('location.search') !== q) return null
    const line = consoleLines(from + 1).find((l) => l.text.includes('[gpu] page budget'))
    const m = line && /page budget (\d+) MiB/.exec(line.text)
    return m ? Number(m[1]) : null
  })
  await sleep(1000)
  await dismissRecover()
  if (budget !== 'default' && mib !== Number(budget)) throw new Error(`asked for a ${budget} MiB budget, the page reports ${mib} MiB`)
  return mib
}

const activeTitle = (): string => page<string>("document.querySelector('.doc-tab.active .doc-tab-title')?.textContent ?? ''")
const tabCount = (): number => page<number>("document.querySelectorAll('.doc-tab').length")

function perfLines(lines: readonly ConsoleLine[], name: string): Json[] {
  return lines
    .filter((l) => l.text.startsWith('[perf] ') && l.text.includes(`"name":"${name}"`))
    .map((l) => JSON.parse(l.text.slice('[perf] '.length)) as Json)
}

async function verify(budget: string, c: CaseFile, pass: Pass, since: number, t0: number): Promise<Result> {
  const shot = join(opts.out, `${budget}-${pass}-${c.name}.png`)
  const result = (golden: Golden | null, lines: readonly ConsoleLine[], problem: string | null): Result => ({
    budget,
    pass,
    name: c.name,
    golden,
    pagesStreamed: perfLines(lines, 'stream').reduce((n, p) => n + (Number(p.pages) || 0), 0),
    evicted: perfLines(lines, 'shrink').reduce((n, p) => n + (Number(p.evicted) || 0), 0),
    ms: Date.now() - t0,
    problem,
    shot,
  })
  await sleep(1500)
  const from = lastSeq()
  press('g', 'Control', 'Alt')
  const seen = await until(`[golden] for ${c.name}`, 600_000, () => {
    if (page<string>('location.search') !== query(budget)) return { reloaded: true, golden: null }
    const hit = consoleLines(from + 1).find((l) => l.text.startsWith('[golden] ') && l.text.includes('"composite"'))
    return hit ? { reloaded: false, golden: JSON.parse(hit.text.slice('[golden] '.length)) as Golden } : null
  }).catch((e: unknown) => ({ reloaded: false, golden: null, error: String(e) }))
  const lines = consoleLines(since + 1)
  if (!seen.golden) return result(null, lines, seen.reloaded ? 'the page reloaded (a source file changed?)' : 'error' in seen ? seen.error : 'no golden')
  cli('shot', WEB, '-o', shot)
  const golden = seen.golden
  const errors = lines.filter((l) => l.level === 'error').map((l) => l.text.slice(0, 200))
  if (errors.length > 0) return result(golden, lines, `console errors: ${errors.join(' | ')}`)
  if (golden.pixels !== c.width * c.height) return result(golden, lines, `compared ${golden.pixels} pixels, the document has ${c.width * c.height}`)
  if (golden.maxDiff > LIMIT) return result(golden, lines, `maxDiff ${golden.maxDiff} > ${LIMIT}`)
  return result(golden, lines, null)
}

async function openCase(budget: string, c: CaseFile): Promise<Result> {
  const base = `parity-${c.name}`
  const t0 = Date.now()
  const since = lastSeq()
  await dismissRecover()
  cli('choose', 'open', c.file)
  press('o', 'Meta')
  const opened = await until(`${base} to open`, 120_000, () => (activeTitle().startsWith(base) ? true : null)).catch((e: unknown) => String(e))
  if (opened !== true) return { budget, pass: 'open', name: c.name, golden: null, pagesStreamed: 0, evicted: 0, ms: Date.now() - t0, problem: opened, shot: '' }
  return verify(budget, c, 'open', since, t0)
}

async function revisitCase(budget: string, c: CaseFile): Promise<Result> {
  const base = `parity-${c.name}`
  const t0 = Date.now()
  const since = lastSeq()
  const xy = page<[number, number] | null>(
    `(() => { const t = [...document.querySelectorAll('.doc-tab')].find((e) => e.querySelector('.doc-tab-title')?.textContent?.startsWith(${JSON.stringify(base)})); if (!t) return null; const r = t.getBoundingClientRect(); return [Math.round(r.x + r.width / 3), Math.round(r.y + r.height / 2)] })()`,
  )
  const fail = (problem: string): Result => ({ budget, pass: 'revisit', name: c.name, golden: null, pagesStreamed: 0, evicted: 0, ms: Date.now() - t0, problem, shot: '' })
  if (!xy) return fail(`no tab for ${base}`)
  const [x, y] = xy
  cli('input', WEB, JSON.stringify([{ type: 'move', x, y }, { type: 'down', x, y, button: 'left' }, { type: 'up', x, y, button: 'left' }]))
  const active = await until(`${base} to become active`, 30_000, () => (activeTitle().startsWith(base) ? true : null)).catch((e: unknown) => String(e))
  if (active !== true) return fail(active)
  return verify(budget, c, 'revisit', since, t0)
}

async function closeAll(): Promise<string | null> {
  for (let n = tabCount(); n > 0; n = tabCount()) {
    press('w', 'Meta')
    const closed = await until('a document to close', 30_000, () => (tabCount() < n ? true : null)).catch(() => false)
    if (!closed) return `closing stopped at ${n} documents (a dialog may be open)`
  }
  return null
}

function report(r: Result): void {
  const g = r.golden
  console.log(
    `parity: ${r.budget.padEnd(7)} ${r.pass.padEnd(7)} ${r.name.padEnd(20)} ${g ? `maxDiff ${g.maxDiff}, over1 ${g.over1}, ${g.pixels} px` : 'no golden'}, ` +
      `${r.pagesStreamed} pages streamed, ${r.evicted} evicted elsewhere, ${(r.ms / 1000).toFixed(1)} s${r.problem ? `  FAIL: ${r.problem}` : ''}`,
  )
}

function buildCases(): string {
  const dir = join(opts.out, 'cases')
  const r = spawnSync(process.execPath, [join(ROOT, 'e2e', 'parity-cases.ts'), dir], { stdio: 'inherit' })
  if (r.status !== 0) {
    console.error('parity: building the case documents failed')
    process.exit(1)
  }
  return dir
}

async function main(): Promise<void> {
  mkdirSync(opts.out, { recursive: true })
  const dir = opts.cases ?? buildCases()
  const manifest = join(dir, 'manifest.json')
  if (!existsSync(manifest)) throw new Error(`no ${manifest}; run bun e2e/parity-cases.ts ${dir} first`)
  const cases = (JSON.parse(readFileSync(manifest, 'utf8')) as CaseFile[]).filter((c) => opts.only.length === 0 || opts.only.includes(c.name))
  if (cases.length === 0) throw new Error('no cases selected')
  const results: Result[] = []
  const budgets: Record<string, number> = {}
  const problems: string[] = []
  for (const budget of opts.budgets) {
    budgets[budget] = await load(budget)
    console.log(`parity: budget ${budget} = ${budgets[budget]} MiB`)
    if (tabCount() > 0) throw new Error('documents are open; parity runs in a fresh page with no documents')
    for (const c of cases) {
      const r = await openCase(budget, c)
      results.push(r)
      report(r)
    }
    for (const c of cases) {
      const r = await revisitCase(budget, c)
      results.push(r)
      report(r)
    }
    const left = await closeAll()
    if (left) problems.push(`${budget}: ${left}`)
  }
  await load('default')
  writeFileSync(join(opts.out, 'results.json'), `${JSON.stringify({ budgets, results, problems }, null, 2)}\n`)
  const failed = results.filter((r) => r.problem !== null)
  if (results.length === 0 || failed.length > 0 || problems.length > 0) {
    console.log(`parity: FAIL ${failed.length} of ${results.length}${problems.length ? `; ${problems.join('; ')}` : ''}`)
    process.exit(1)
  }
  console.log(`parity: PASS ${results.length} runs (${cases.length} cases x ${opts.budgets.length} budgets x open/revisit), maxDiff <= ${LIMIT}; results in ${opts.out}`)
}

await main()

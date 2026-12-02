import { spawnSync } from 'node:child_process'
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const CLI = process.env.ACDEV_CLI ?? join(ROOT, '..', 'build', 'acdev-o22')
const WEB = process.env.ACDEV_WEB ?? /"id"\s*:\s*"([^"]+)"/.exec(readFileSync(join(ROOT, 'acde.config.jsonc'), 'utf8'))?.[1] ?? 'dopame-prism'
const RECOVER = 'Recover Documents'
const LIMIT = 1
const PREFIX_STEPS = 24

interface Options {
  readonly session: string
  readonly cases: string | null
  readonly budgets: readonly string[]
  readonly out: string
  readonly only: readonly string[]
  readonly query: string
  readonly early: boolean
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
  readonly prefix?: readonly PrefixStep[]
}

interface PrefixCheck {
  readonly cut: number
  readonly cached: boolean
  readonly pending: boolean
  readonly pixels: number
  readonly maxDiff: number
  readonly differing: number
  readonly box?: unknown
  readonly evicted?: number
  readonly missing?: number
  readonly prefixDiff?: number
  readonly prefixDiffering?: number
  readonly prefixBox?: unknown
  readonly verified?: number
  readonly mismatched?: number
  readonly worst?: unknown
}

interface PrefixStep {
  readonly step: string
  readonly check: PrefixCheck | null
  readonly again?: PrefixCheck | null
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
  let query = ''
  let early = false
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
    else if (a === '--query') query = next()
    else if (a === '--early') early = true
    else usage()
  }
  if (!session) usage()
  return { session, cases, budgets, out, only, query, early }
}

function usage(): never {
  console.error('usage: bun e2e/parity.ts --session <acdev dev pid> [--cases dir] [--budgets default,16] [--only name,...] [--out dir] [--query pagedelay=50-400] [--early]')
  console.error('Needs a running acdev dev of this repo; ACDEV_SESSION may replace --session, ACDEV_CLI the runtime path.')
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

const MODAL = `document.querySelector('[aria-modal="true"]')?.getAttribute('aria-label') ?? null`

const modal = (): string | null => page<string | null>(MODAL)

class Blocked extends Error {}

async function clearModal(when: string): Promise<void> {
  for (let i = 0; i < 10; i++) {
    const open = modal()
    if (open === null) return
    if (open !== RECOVER) throw new Blocked(`the "${open}" dialog is open ${when}; parity needs a page with no dialog`)
    press('Escape')
    await sleep(400)
  }
  throw new Blocked(`the ${RECOVER} dialog stays open after 10 Escapes ${when}`)
}

async function settle(from: number): Promise<void> {
  const line = await until('the page to report journal.list ([recovery] line)', 60_000, () => consoleLines(from + 1).find((l) => l.text.startsWith('[recovery] ')) ?? null)
  const offered = /^\[recovery\] (\d+) journals offered/.exec(line.text)
  if (offered && Number(offered[1]) > 0) {
    await until(`the ${RECOVER} dialog`, 15_000, () => (modal() === RECOVER ? true : null)).catch(() => null)
    console.log(`parity: ${offered[1]} journals offered (left by earlier page loads or other sessions); closing ${RECOVER} with Escape`)
  }
  await clearModal('after the page loaded')
}

function query(budget: string): string {
  return `${budget === 'default' ? '?perf' : `?perf&budget=${budget}`}${opts.query ? `&${opts.query}` : ''}`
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
  await settle(from)
  if (budget !== 'default' && mib !== Number(budget)) throw new Error(`asked for a ${budget} MiB budget, the page reports ${mib} MiB`)
  return mib
}

const activeTitle = (): string => page<string>("document.querySelector('.doc-tab.active .doc-tab-title')?.textContent ?? ''")
const tabCount = (): number => page<number>("document.querySelectorAll('.doc-tab').length + (parseInt(document.querySelector('.doc-tabs-more')?.getAttribute('title') ?? '0', 10) || 0)")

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
  const early = opts.early ? await earlySteps() : []
  await sleep(1500)
  await clearModal(`before the golden of ${c.name}`)
  const from = lastSeq()
  press('g', 'Control', 'Alt')
  const seen = await until(`[golden] for ${c.name}`, 600_000, () => {
    const [search, open] = page<[string, string | null]>(`[location.search, ${MODAL}]`)
    if (search !== query(budget)) return { reloaded: true, golden: null }
    if (open !== null) return { reloaded: false, golden: null, error: `the "${open}" dialog opened while waiting for the golden` }
    const hit = consoleLines(from + 1).find((l) => l.text.startsWith('[golden] ') && l.text.includes('"composite"'))
    return hit ? { reloaded: false, golden: JSON.parse(hit.text.slice('[golden] '.length)) as Golden } : null
  }).catch((e: unknown) => ({ reloaded: false, golden: null, error: String(e) }))
  const lines = consoleLines(since + 1)
  if (!seen.golden) return result(null, lines, seen.reloaded ? 'the page reloaded (a source file changed?)' : ('error' in seen && seen.error) || 'no golden')
  cli('shot', WEB, '-o', shot)
  const golden = seen.golden
  const errors = lines.filter((l) => l.level === 'error').map((l) => l.text.slice(0, 200))
  if (errors.length > 0) return result(golden, lines, `console errors: ${errors.join(' | ')}`)
  if (golden.pixels !== c.width * c.height) return result(golden, lines, `compared ${golden.pixels} pixels, the document has ${c.width * c.height}`)
  if (golden.maxDiff > LIMIT) return result(golden, lines, `maxDiff ${golden.maxDiff} > ${LIMIT}`)
  const prefix = [...early, ...(await prefixSteps())]
  const bad = prefix.find((p) =>
    !p.check || p.check.pixels === 0 || (p.check.mismatched ?? 0) > 0 || (p.step.startsWith('early:') ? !p.check.pending && p.check.maxDiff > 0 : p.check.pending || p.check.maxDiff > 0),
  )
  const done = { ...result(golden, lines, null), prefix }
  if (bad) {
    const again = bad.check ? (await prefixCheck(`${bad.step}, again after 3 s`, 3000)).check : null
    const detail = (c: PrefixCheck) =>
      `maxDiff ${c.maxDiff}, ${c.differing} px differ${c.pending ? ', pending' : ''}, box ${JSON.stringify(c.box)}, evicted ${c.evicted}, missing ${c.missing}` +
      `${c.prefixDiff !== undefined ? `, prefix maxDiff ${c.prefixDiff} (${c.prefixDiffering} px, box ${JSON.stringify(c.prefixBox)})` : ''}` +
      `${c.verified !== undefined ? `, frames verified ${c.verified}, mismatched ${c.mismatched}${c.worst ? `, worst ${JSON.stringify(c.worst)}` : ''}` : ''}`
    return {
      ...done,
      prefix: prefix.map((p) => (p === bad ? { ...p, again } : p)),
      problem: `prefix cache ${bad.step}: ${bad.check ? `${detail(bad.check)}; again after 3 s: ${again ? detail(again) : 'no [prefix] line'}` : 'no [prefix] line'}`,
    }
  }
  return done
}

function rowXY(which: 'first' | 'last', part: string): [number, number] | null {
  return page<[number, number] | null>(
    `(() => { const rows = [...document.querySelectorAll('.layers-list .layer-row[data-id]')]; const row = rows[${which === 'first' ? 0 : 'rows.length - 1'}]; const e = row?.querySelector(${JSON.stringify(part)}); if (!e) return null; e.scrollIntoView({ block: 'center' }); const r = e.getBoundingClientRect(); return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)] })()`,
  )
}

function click(xy: [number, number]): void {
  const [x, y] = xy
  cli('input', WEB, JSON.stringify([{ type: 'move', x, y }, { type: 'down', x, y, button: 'left' }, { type: 'up', x, y, button: 'left' }]))
}

function scrubOpacity(checkHalfway = false): boolean {
  const xy = page<[number, number] | null>(
    "(() => { const e = [...document.querySelectorAll('.layers-controls .field-label.scrub')].find((e) => e.textContent.trim() === 'Opacity:'); if (!e) return null; const r = e.getBoundingClientRect(); return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)] })()",
  )
  if (!xy) return false
  const [x, y] = xy
  const events: unknown[] = [{ type: 'move', x, y }, { type: 'down', x, y, button: 'left' }]
  for (let i = 1; i <= PREFIX_STEPS; i++) {
    events.push({ type: 'move', x: x - Math.round(Math.sin((Math.PI * i) / PREFIX_STEPS) * 30), y })
    if (checkHalfway && i === PREFIX_STEPS / 2) {
      for (const key of ['Control', 'Alt', 'Shift', 'p']) events.push({ type: 'keydown', key })
      for (const key of ['p', 'Shift', 'Alt', 'Control']) events.push({ type: 'keyup', key })
    }
  }
  events.push({ type: 'up', x, y, button: 'left' })
  cli('input', WEB, JSON.stringify(events))
  return true
}

async function prefixCheck(step: string, wait = 1500, pressedAfter: number | null = null): Promise<PrefixStep> {
  const from = pressedAfter ?? lastSeq()
  if (pressedAfter === null) {
    await sleep(wait)
    press('p', 'Control', 'Alt', 'Shift')
  }
  const line = await until(`[prefix] after ${step}`, 60_000, () => consoleLines(from + 1).find((l) => l.text.startsWith('[prefix] ')) ?? null).catch(() => null)
  return { step, check: line ? (JSON.parse(line.text.slice('[prefix] '.length)) as PrefixCheck) : null }
}

async function earlySteps(): Promise<PrefixStep[]> {
  const top = rowXY('first', '.layer-name')
  if (!top) return [{ step: 'early: find the top layer', check: null }]
  click(top)
  const steps: PrefixStep[] = []
  for (const [label, keys] of [
    ['early: drag top opacity while pages stream', null],
    ['early: zoom in, drag top opacity', ['=', 'Meta']],
    ['early: zoom out, drag top opacity', ['-', 'Meta']],
    ['early: zoom out again, drag top opacity', ['-', 'Meta']],
    ['early: zoom out a third time, drag top opacity', ['-', 'Meta']],
    ['early: fit, drag top opacity', ['0', 'Meta']],
  ] as const) {
    if (keys) press(keys[0], keys[1])
    if (!scrubOpacity()) return [...steps, { step: `${label}: find the Opacity scrub label`, check: null }]
    steps.push(await prefixCheck(label, 300))
  }
  const from = lastSeq()
  if (scrubOpacity(true)) steps.push(await prefixCheck('early: check halfway through a drag', 0, from))
  return steps
}

async function prefixSteps(): Promise<PrefixStep[]> {
  const steps: PrefixStep[] = []
  const top = rowXY('first', '.layer-name')
  if (!top) return [{ step: 'find the top layer', check: null }]
  click(top)
  await sleep(500)
  if (!scrubOpacity()) return [{ step: 'find the Opacity scrub label', check: null }]
  steps.push(await prefixCheck('drag top opacity'))
  const eye = rowXY('last', '.layer-eye')
  if (eye) {
    click(eye)
    await sleep(800)
    scrubOpacity()
    steps.push(await prefixCheck('hide the bottom layer, drag top opacity'))
    click(eye)
    await sleep(800)
    scrubOpacity()
    steps.push(await prefixCheck('show the bottom layer, drag top opacity'))
  }
  return steps
}

async function openCase(budget: string, c: CaseFile): Promise<Result> {
  const base = `parity-${c.name}`
  const t0 = Date.now()
  const since = lastSeq()
  await clearModal(`before opening ${c.name}`)
  cli('choose', 'open', c.file)
  press('o', 'Meta')
  const opened = await until(`${base} to open`, 120_000, () => {
    if (activeTitle().startsWith(base)) return true
    const open = modal()
    return open === null ? null : `the "${open}" dialog opened instead of ${base}`
  }).catch((e: unknown) => String(e))
  if (opened !== true) return { budget, pass: 'open', name: c.name, golden: null, pagesStreamed: 0, evicted: 0, ms: Date.now() - t0, problem: opened, shot: '' }
  return verify(budget, c, 'open', since, t0)
}

async function revisitCase(budget: string, c: CaseFile): Promise<Result> {
  const base = `parity-${c.name}`
  const t0 = Date.now()
  const since = lastSeq()
  await clearModal(`before revisiting ${c.name}`)
  const xy = page<[number, number] | null>(
    `(() => { const t = [...document.querySelectorAll('.doc-tab')].find((e) => e.querySelector('.doc-tab-title')?.textContent?.startsWith(${JSON.stringify(base)})); if (!t) return null; const r = t.getBoundingClientRect(); return [Math.round(r.x + r.width / 3), Math.round(r.y + r.height / 2)] })()`,
  )
  const fail = (problem: string): Result => ({ budget, pass: 'revisit', name: c.name, golden: null, pagesStreamed: 0, evicted: 0, ms: Date.now() - t0, problem, shot: '' })
  const centre = (selector: string): [number, number] | null =>
    page<[number, number] | null>(`(() => { const t = ${selector}; if (!t) return null; const r = t.getBoundingClientRect(); return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)] })()`)
  let target = xy
  if (!target) {
    const more = centre("document.querySelector('.doc-tabs-more')")
    if (!more) return fail(`no tab for ${base}`)
    click(more)
    await sleep(400)
    target = centre(`[...document.querySelectorAll('.menu-item')].find((e) => e.querySelector('.menu-label')?.textContent?.startsWith(${JSON.stringify(base)}))`)
    if (!target) return fail(`no tab or overflow entry for ${base}`)
  }
  const [x, y] = target
  cli('input', WEB, JSON.stringify([{ type: 'move', x, y }, { type: 'down', x, y, button: 'left' }, { type: 'up', x, y, button: 'left' }]))
  const active = await until(`${base} to become active`, 30_000, () => (activeTitle().startsWith(base) ? true : null)).catch((e: unknown) => String(e))
  if (active !== true) return fail(active)
  return verify(budget, c, 'revisit', since, t0)
}

async function closeAll(): Promise<string | null> {
  for (let n = tabCount(); n > 0; n = tabCount()) {
    press('w', 'Meta')
    await sleep(500)
    const discard = page<[number, number] | null>(
      "(() => { const b = [...document.querySelectorAll('button')].find((b) => b.textContent.trim() === 'Don’t Save'); if (!b) return null; const r = b.getBoundingClientRect(); return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)] })()",
    )
    if (discard) click(discard)
    const closed = await until('a document to close', 30_000, () => (tabCount() < n ? true : null)).catch(() => false)
    if (!closed) return `closing stopped at ${n} documents (a dialog may be open)`
  }
  return null
}

function report(r: Result): void {
  const g = r.golden
  console.log(
    `parity: ${r.budget.padEnd(7)} ${r.pass.padEnd(7)} ${r.name.padEnd(20)} ${g ? `maxDiff ${g.maxDiff}, over1 ${g.over1}, ${g.pixels} px` : 'no golden'}, ` +
      `${r.pagesStreamed} pages streamed, ${r.evicted} evicted elsewhere, ` +
      `prefix ${(r.prefix ?? []).map((p) => (p.check ? `${p.check.cached ? 'cached' : 'uncached'} cut ${p.check.cut} maxDiff ${p.check.maxDiff}${p.check.verified !== undefined ? ` (${p.check.verified} frames verified)` : ''}` : 'none')).join(' / ') || '-'}, ` +
      `${(r.ms / 1000).toFixed(1)} s${r.problem ? `  FAIL: ${r.problem}` : ''}`,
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
  try {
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
  } catch (e) {
    if (!(e instanceof Blocked)) throw e
    problems.push(`stopped: ${e.message}`)
  }
  writeFileSync(join(opts.out, 'results.json'), `${JSON.stringify({ budgets, results, problems }, null, 2)}\n`)
  const failed = results.filter((r) => r.problem !== null)
  if (results.length === 0 || failed.length > 0 || problems.length > 0) {
    console.log(`parity: FAIL ${failed.length} of ${results.length}${problems.length ? `; ${problems.join('; ')}` : ''}`)
    process.exit(1)
  }
  const checks = results.flatMap((r) => r.prefix ?? [])
  const cached = checks.filter((p) => p.check?.cached).length
  console.log(`parity: PASS ${results.length} runs (${cases.length} cases x ${opts.budgets.length} budgets x open/revisit), maxDiff <= ${LIMIT}; prefix cache ${checks.length} checks (${cached} cached) maxDiff 0; results in ${opts.out}`)
}

await main()

import { readdirSync, readFileSync } from 'node:fs'
import { dirname, join, normalize, relative } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..', 'apps', 'editor-ui', 'src')

const LAYERS: readonly (readonly string[])[] = [
  ['model'],
  ['formats', 'platform'],
  ['paint'],
  ['render', 'session'],
  ['state'],
  ['actions'],
  ['ui'],
  ['main.tsx'],
]

const FORBIDDEN: readonly { readonly from: string; readonly to: string; readonly why: string }[] = [
  { from: 'ui/', to: 'actions/core/internal.ts', why: 'the UI goes through actions/index.ts, not the commands\' shared internals' },
]

const RANK = new Map<string, number>(LAYERS.flatMap((names, rank) => names.map((n) => [n, rank] as const)))

function layerOf(path: string): string {
  const top = path.split('/')[0] ?? ''
  if (!RANK.has(top)) throw new Error(`${path}: top-level entry "${top}" has no layer; add it to LAYERS in tools/check-layers.ts`)
  return top
}

function walk(dir: string): string[] {
  return readdirSync(dir, { withFileTypes: true }).flatMap((e) => {
    const p = join(dir, e.name)
    if (e.isDirectory()) return walk(p)
    return /\.tsx?$/.test(e.name) ? [p] : []
  })
}

const IMPORT = /(^|\n)\s*(import|export)\s+(type\s+)?([^'";]*?)\s*from\s*'(\.{1,2}\/[^']+)'|import\(\s*'(\.{1,2}\/[^']+)'\s*\)/g

interface Edge { readonly from: string; readonly to: string; readonly typeOnly: boolean }

function edges(file: string): Edge[] {
  const text = readFileSync(file, 'utf8')
  const from = relative(ROOT, file)
  const out: Edge[] = []
  for (const m of text.matchAll(IMPORT)) {
    const spec = m[5] ?? m[6] ?? ''
    const to = normalize(join(dirname(from), spec))
    const clause = m[4] ?? ''
    const allTypes = /^\{[^}]*\}$/.test(clause.trim()) && clause.replace(/[{}\s]/g, '').split(',').filter(Boolean).every((n) => n.startsWith('type'))
    out.push({ from, to, typeOnly: m[6] !== undefined || m[3] !== undefined || allTypes })
  }
  return out
}

const files = walk(ROOT)
const all = files.map(edges)
const bad: string[] = []
for (const e of all.flat()) {
  const a = layerOf(e.from)
  const b = layerOf(e.to)
  if (a === b) continue
  if (RANK.get(b)! < RANK.get(a)!) continue
  bad.push(`${e.from} -> ${e.to}${e.typeOnly ? ' (type)' : ''}`)
}

for (const e of all.flat()) {
  const rule = FORBIDDEN.find((r) => e.from.startsWith(r.from) && e.to === r.to)
  if (rule) bad.push(`${e.from} -> ${e.to} (forbidden: ${rule.why})`)
}

const TEST_FILE = /\.test\.tsx?$/

const BARREL_BYPASS = new Set<string>([])

const UI_VALUE_IMPORTS = new Set<string>([
  'ui/app/app.tsx -> render/cpu/display.ts',
  'ui/app/app.tsx -> render/gpu/device.ts',
  'ui/app/app.tsx -> session/protocol.ts',
  'ui/app/app.tsx -> session/session.ts',
  'ui/app/gpuDevice.ts -> render/gpu/budget.ts',
  'ui/app/gpuDevice.ts -> render/gpu/device.ts',
  'ui/app/gpuDevice.ts -> render/gpu/engine.ts',
  'ui/dialogs/prefs/preferences.tsx -> session/session.ts',
  'ui/viewport/gestures/select.ts -> session/magnetic.ts',
])

const stale: string[] = []
const seen = new Set<string>()
for (const e of all.flat()) {
  if (!e.from.startsWith('ui/')) continue
  const edge = `${e.from} -> ${e.to}`
  if (e.to.startsWith('actions/') && e.to !== 'actions/index.ts' && e.to !== 'actions/core/internal.ts') {
    if (BARREL_BYPASS.has(edge)) seen.add(`barrel ${edge}`)
    else bad.push(`${edge} (forbidden: the UI imports commands only through actions/index.ts; BARREL_BYPASS only shrinks)`)
  }
  if (!e.typeOnly && (e.to.startsWith('render/') || e.to.startsWith('session/'))) {
    if (UI_VALUE_IMPORTS.has(edge)) seen.add(`value ${edge}`)
    else bad.push(`${edge} (forbidden: the UI imports only types from render/ and session/; UI_VALUE_IMPORTS only shrinks)`)
  }
}
for (const edge of BARREL_BYPASS) if (!seen.has(`barrel ${edge}`)) stale.push(`BARREL_BYPASS: ${edge}`)
for (const edge of UI_VALUE_IMPORTS) if (!seen.has(`value ${edge}`)) stale.push(`UI_VALUE_IMPORTS: ${edge}`)
for (const entry of stale) bad.push(`${entry} (stale exception: the import is gone, remove the entry)`)

for (const e of all.flat()) {
  if (TEST_FILE.test(e.to) && !TEST_FILE.test(e.from)) bad.push(`${e.from} -> ${e.to} (forbidden: only tests may import a *.test.ts file)`)
}
const tests = files.filter((f) => TEST_FILE.test(f)).length

const BACKEND = join(dirname(fileURLToPath(import.meta.url)), '..', 'apps', 'editor-backend')
const CORE = 'core/'
const CORE_TEST_MODULES = new Set(['node:test', 'node:assert/strict'])
const SPECIFIER = /(?:^|\n)\s*(?:import|export)\s[^'";]*?from\s*'([^']+)'|(?:^|\n)\s*import\s*'([^']+)'|import\(\s*'([^']+)'\s*\)|require\(\s*'([^']+)'\s*\)|\/\/\/\s*<reference\s+types="([^"]+)"/g

const backendFiles = walk(BACKEND).map((f) => relative(BACKEND, f))
const coreFiles = backendFiles.filter((f) => f.startsWith(CORE))
for (const file of coreFiles) {
  const isTest = TEST_FILE.test(file)
  for (const m of readFileSync(join(BACKEND, file), 'utf8').matchAll(SPECIFIER)) {
    const spec = m[1] ?? m[2] ?? m[3] ?? m[4] ?? m[5] ?? ''
    const where = `apps/editor-backend/${file} -> ${spec}`
    if (spec.startsWith('.')) {
      if (!normalize(join(dirname(file), spec)).startsWith(CORE)) bad.push(`${where} (forbidden: the backend core imports only core files, never an adapter)`)
    } else if (isTest && CORE_TEST_MODULES.has(spec)) continue
    else bad.push(`${where} (forbidden: the backend core runs on any runtime, so no node:, bun: or package imports)`)
  }
}

const ACDE = 'acde/'
const ACDE_MODULES = new Set(['acde:backend'])
const acdeFiles = backendFiles.filter((f) => f.startsWith(ACDE))
for (const file of acdeFiles) {
  const isTest = TEST_FILE.test(file)
  for (const m of readFileSync(join(BACKEND, file), 'utf8').matchAll(SPECIFIER)) {
    const spec = m[1] ?? m[2] ?? m[3] ?? m[4] ?? m[5] ?? ''
    const where = `apps/editor-backend/${file} -> ${spec}`
    if (spec.startsWith('.')) {
      const target = normalize(join(dirname(file), spec))
      if (!target.startsWith(ACDE) && !target.startsWith(CORE)) bad.push(`${where} (forbidden: the acde adapter imports only its own files and the core)`)
    } else if (ACDE_MODULES.has(spec) || (isTest && CORE_TEST_MODULES.has(spec))) continue
    else bad.push(`${where} (forbidden: the acde adapter runs in the acde backend isolate, so only acde:backend besides relative imports)`)
  }
}

const graph = new Map<string, string[]>(files.map((f) => [relative(ROOT, f), []]))
for (const e of all.flat()) if (!e.typeOnly && graph.has(e.to)) graph.get(e.from)!.push(e.to)

function cycles(): string[][] {
  const index = new Map<string, number>()
  const low = new Map<string, number>()
  const stack: string[] = []
  const onStack = new Set<string>()
  const found: string[][] = []
  let next = 0
  const visit = (v: string): void => {
    index.set(v, next)
    low.set(v, next)
    next++
    stack.push(v)
    onStack.add(v)
    for (const w of graph.get(v) ?? []) {
      if (!index.has(w)) {
        visit(w)
        low.set(v, Math.min(low.get(v)!, low.get(w)!))
      } else if (onStack.has(w)) low.set(v, Math.min(low.get(v)!, index.get(w)!))
    }
    if (low.get(v) !== index.get(v)) return
    const group: string[] = []
    for (;;) {
      const w = stack.pop()!
      onStack.delete(w)
      group.push(w)
      if (w === v) break
    }
    if (group.length > 1) found.push(group.sort())
  }
  for (const v of graph.keys()) if (!index.has(v)) visit(v)
  return found
}

const loops = cycles()
const order = LAYERS.map((l) => l.join(' | ')).join('  <  ')
if (bad.length > 0 || loops.length > 0) {
  if (bad.length > 0) console.error(`layer check: ${bad.length} upward, sideways or forbidden imports`)
  for (const line of bad.sort()) console.error(`  ${line}`)
  if (loops.length > 0) console.error(`layer check: ${loops.length} import cycles (value imports)`)
  for (const group of loops) console.error(`  ${group.join(' <-> ')}`)
  console.error(`order, lowest first: ${order}`)
  process.exit(1)
}
console.log(
  `layer check: ok, ${files.length} files (${tests} tests, held to the same rules), no cycles (${order}); ` +
    `exceptions left: ${BARREL_BYPASS.size} UI imports past actions/index.ts, ${UI_VALUE_IMPORTS.size} UI value imports from render/ or session/; ` +
    `backend core: ${coreFiles.length} files import only core files (tests also node:test and node:assert/strict); ` +
    `acde adapter: ${acdeFiles.length} files import only core, own files and acde:backend`,
)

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
  { from: 'ui/', to: 'actions/internal.ts', why: 'the UI goes through actions/index.ts, not the commands\' shared internals' },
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

const BARREL_BYPASS = new Set<string>([
  'ui/app/app.tsx -> actions/guides.ts',
  'ui/app/app.tsx -> actions/macros.ts',
  'ui/app/app.tsx -> actions/recovery.ts',
  'ui/app/canvasMenu.tsx -> actions/guides.ts',
  'ui/app/menus.ts -> actions/cleanup.ts',
  'ui/app/menus.ts -> actions/copyCss.ts',
  'ui/app/menus.ts -> actions/guides.ts',
  'ui/app/menus.ts -> actions/imageAssets.ts',
  'ui/app/menus.ts -> actions/lutExport.ts',
  'ui/app/menus.ts -> actions/svgExport.ts',
  'ui/app/menus.ts -> actions/text.ts',
  'ui/dialogs/batch.tsx -> actions/batch.ts',
  'ui/dialogs/bitmap.tsx -> actions/image.ts',
  'ui/dialogs/conditionalMode.tsx -> actions/image.ts',
  'ui/dialogs/contactSheet.tsx -> actions/contactSheet.ts',
  'ui/dialogs/documents.tsx -> actions/recovery.ts',
  'ui/dialogs/edit.tsx -> actions/guides.ts',
  'ui/dialogs/exportAs.tsx -> actions/svgExport.ts',
  'ui/dialogs/loadStack.tsx -> actions/loadStack.ts',
  'ui/dialogs/mergeHdr.tsx -> actions/mergeHdr.ts',
  'ui/dialogs/photomerge.tsx -> actions/photomerge.ts',
  'ui/dialogs/search.tsx -> actions/text.ts',
  'ui/dialogs/strokePath.tsx -> actions/paths.ts',
  'ui/dialogs/variables.tsx -> actions/dataSets.ts',
  'ui/overlays/guide.tsx -> actions/guides.ts',
  'ui/overlays/rulers.tsx -> actions/guides.ts',
  'ui/panels/actions.tsx -> actions/macros.ts',
  'ui/panels/layerMenus.tsx -> actions/text.ts',
  'ui/panels/textStyles.tsx -> actions/textStyles.ts',
  'ui/panels/toolPresets.tsx -> actions/toolPresets.ts',
  'ui/viewport/gestures/guide.ts -> actions/guides.ts',
  'ui/viewport/gestures/index.ts -> actions/guides.ts',
  'ui/viewport/gestures/move.ts -> actions/guides.ts',
  'ui/viewport/gestures/select.ts -> actions/guides.ts',
  'ui/viewport/gestures/shapes.ts -> actions/guides.ts',
  'ui/viewport/viewport.tsx -> actions/guides.ts',
])

const UI_VALUE_IMPORTS = new Set<string>([
  'ui/app/app.tsx -> render/cpu/display.ts',
  'ui/app/app.tsx -> render/gpu/device.ts',
  'ui/app/app.tsx -> session/protocol.ts',
  'ui/app/app.tsx -> session/session.ts',
  'ui/app/gpuDevice.ts -> render/gpu/budget.ts',
  'ui/app/gpuDevice.ts -> render/gpu/device.ts',
  'ui/app/gpuDevice.ts -> render/gpu/engine.ts',
  'ui/dialogs/preferences.tsx -> session/session.ts',
  'ui/viewport/gestures/select.ts -> session/magnetic.ts',
])

const stale: string[] = []
const seen = new Set<string>()
for (const e of all.flat()) {
  if (!e.from.startsWith('ui/')) continue
  const edge = `${e.from} -> ${e.to}`
  if (e.to.startsWith('actions/') && e.to !== 'actions/index.ts' && e.to !== 'actions/internal.ts') {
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
    `exceptions left: ${BARREL_BYPASS.size} UI imports past actions/index.ts, ${UI_VALUE_IMPORTS.size} UI value imports from render/ or session/`,
)

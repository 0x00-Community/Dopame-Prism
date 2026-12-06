import { readdirSync, readFileSync } from 'node:fs'
import { dirname, join, relative } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const PAGE = 'apps/editor-ui/src/'
const SOURCE_DIRS = ['apps/editor-ui/src', 'apps/editor-backend', 'e2e', 'tools', 'packages/contracts']
const SCRIPT_DIRS = ['e2e', 'tools']
const TEST_FILE = /\.test\.tsx?$/

const MAX_LINES = 600

const LONG_FILES: Readonly<Record<string, number>> = {}

const STORAGE_MODULE = 'apps/editor-ui/src/platform/storage.ts'
const STORAGE_SHORT = STORAGE_MODULE.slice(PAGE.length)

const STORAGE_SITES: Readonly<Record<string, number>> = {
  'apps/editor-ui/src/platform/legacyStorage.ts': 2,
}

const E2E_HELPER = /^\s*(?:async\s+)?function\s+(cli|page)\s*[<(]/m

const STATE_DIRS = ['apps/editor-ui/src/', 'apps/editor-backend/']

type Context = 'Application' | 'Workspace' | 'Document' | 'Tool Session' | 'Render' | 'call-local'

const MODULE_STATE: Readonly<Record<string, Context>> = {
  'apps/editor-ui/src/actions/core/activeDocument.ts hooks': 'Workspace',
  'apps/editor-ui/src/actions/core/history.ts toggled': 'Document',
  'apps/editor-ui/src/actions/document/documents.ts pendingClose': 'Workspace',
  'apps/editor-ui/src/actions/document/documents.ts untitled': 'Workspace',
  'apps/editor-ui/src/actions/document/files.ts svgNote': 'Workspace',
  'apps/editor-ui/src/actions/document/proof.ts listing': 'Application',
  'apps/editor-ui/src/actions/document/recovery.ts running': 'Workspace',
  'apps/editor-ui/src/actions/export/copyCss.ts gradientSeq': 'call-local',
  'apps/editor-ui/src/actions/export/copyCss.ts svgPixels': 'Application',
  'apps/editor-ui/src/actions/export/imageAssets.ts watch': 'Document',
  'apps/editor-ui/src/actions/filters/contentAwareFill.ts caFillEdit': 'Tool Session',
  'apps/editor-ui/src/actions/image/adjust.ts pickHandler': 'Tool Session',
  'apps/editor-ui/src/actions/layers/clipboard.ts clipboard': 'Application',
  'apps/editor-ui/src/actions/layers/styleClipboard.ts clipboard': 'Application',
  'apps/editor-ui/src/actions/paint/remove.ts removeEdit': 'Tool Session',
  'apps/editor-ui/src/actions/select/annotations.ts queue': 'Document',
  'apps/editor-ui/src/actions/transform/transform.ts lastTransform': 'Workspace',
  'apps/editor-ui/src/model/layerTree.ts TABLES': 'Application',
  'apps/editor-ui/src/paint/brushTexture.ts cache': 'Application',
  'apps/editor-ui/src/paint/fonts.ts current': 'Application',
  'apps/editor-ui/src/paint/fonts.ts listeners': 'Application',
  'apps/editor-ui/src/paint/fonts.ts pending': 'Application',
  'apps/editor-ui/src/paint/text.ts cache': 'Application',
  'apps/editor-ui/src/paint/text.ts featureCache': 'Application',
  'apps/editor-ui/src/platform/canvasLimits.ts side': 'Application',
  'apps/editor-ui/src/platform/flags.ts parsed': 'Application',
  'apps/editor-ui/src/platform/perf.ts perf': 'Application',
  'apps/editor-ui/src/platform/rpc.ts documentOpen': 'Application',
  'apps/editor-ui/src/platform/rpc.ts sequence': 'Application',
  'apps/editor-ui/src/platform/rpc.ts workerLost': 'Application',
  'apps/editor-ui/src/platform/viewport.ts port': 'Workspace',
  'apps/editor-ui/src/render/cpu/checker.ts checkerTile': 'Render',
  'apps/editor-ui/src/session/assets.ts warnedNoDigest': 'Application',
  'apps/editor-ui/src/session/displayFactory.ts display': 'Render',
  'apps/editor-ui/src/session/displayFactory.ts history': 'Application',
  'apps/editor-ui/src/session/magnetic.ts cache': 'Tool Session',
  'apps/editor-ui/src/session/magnetic.ts listener': 'Tool Session',
  'apps/editor-ui/src/state/dialogMemory.ts memory': 'Application',
  'apps/editor-ui/src/state/dialogMemory.ts seeds': 'Application',
  'apps/editor-ui/src/state/dialogMemory.ts sessions': 'Workspace',
  'apps/editor-ui/src/state/notify.ts next': 'Workspace',
  'apps/editor-ui/src/state/presets/macroStore.ts nextId': 'Workspace',
  'apps/editor-ui/src/state/presets/macroStore.ts replaying': 'Workspace',
  'apps/editor-ui/src/state/store.ts store': 'Application',
  'apps/editor-ui/src/ui/app/commandCache.ts cached': 'Workspace',
  'apps/editor-ui/src/ui/app/gpuDevice.ts current': 'Render',
  'apps/editor-ui/src/ui/app/menuBar.tsx returnTo': 'Workspace',
  'apps/editor-ui/src/ui/app/shortcutOverrides.ts unmapped': 'Application',
  'apps/editor-ui/src/ui/dialogs/automate/photomerge.tsx entryCount': 'Tool Session',
  'apps/editor-ui/src/ui/dialogs/file/rawOptions.tsx last': 'Application',
  'apps/editor-ui/src/ui/dialogs/frame.tsx frames': 'Workspace',
  'apps/editor-ui/src/ui/dialogs/image/statistics.tsx remembered': 'Application',
  'apps/editor-ui/src/ui/hooks/dialogNav.ts holders': 'Workspace',
  'apps/editor-ui/src/ui/hooks/dialogNav.ts space': 'Workspace',
  'apps/editor-ui/src/ui/hooks/pointer.ts current': 'Workspace',
  'apps/editor-ui/src/ui/hooks/pointer.ts listeners': 'Workspace',
  'apps/editor-ui/src/ui/overlays/rulers.tsx LABEL_WIDTHS': 'Render',
  'apps/editor-ui/src/ui/overlays/text.tsx typedAt': 'Tool Session',
  'apps/editor-ui/src/ui/panels/glyphs.tsx notdef': 'Application',
  'apps/editor-ui/src/ui/panels/glyphs.tsx shown': 'Application',
  'apps/editor-ui/src/ui/viewport/gestures/paths.ts lastClick': 'Tool Session',
  'apps/editor-ui/src/ui/viewport/gestures/select.ts guide': 'Tool Session',
  'apps/editor-ui/src/ui/viewport/gestures/select.ts lastCursor': 'Tool Session',
  'apps/editor-ui/src/ui/viewport/gestures/select.ts startPending': 'Tool Session',
  'apps/editor-ui/src/ui/viewport/gestures/spring.ts springTools': 'Workspace',
  'apps/editor-ui/src/ui/widgets/panel.tsx foldListeners': 'Workspace',
  'apps/editor-ui/src/ui/widgets/popover.tsx installed': 'Workspace',
  'apps/editor-ui/src/ui/widgets/popover.tsx stack': 'Workspace',
}

const IMMUTABLE_CLASSES: ReadonlySet<string> = new Set(['TextEncoder', 'TextDecoder', 'UniformLayout'])

interface ModuleState {
  readonly name: string
  readonly kind: 'let' | 'collection' | 'static field' | 'instance'
  readonly line: number
}

function moduleState(body: string): ModuleState[] {
  const out: ModuleState[] = []
  body.split('\n').forEach((text, i) => {
    const line = i + 1
    const top = /^(?:export\s+)?(let|var)\s+([A-Za-z_$][\w$]*)/.exec(text)
    if (top) return void out.push({ name: top[2]!, kind: 'let', line })
    const decl = /^(?:export\s+)?const\s+([A-Za-z_$][\w$]*)\s*(?::\s*([^=]+?))?\s*=\s*(.*)$/.exec(text)
    if (decl) {
      const [, name, type = '', value = ''] = decl
      const readonly = /^(Readonly|readonly\b)/.test(type.trim()) || /\bas\s+(Readonly|readonly\b|const\b)/.test(value)
      const made = /^new\s+([A-Za-z_$][\w$.]*)/.exec(value)
      if (made && (made[1] === 'WeakMap' || made[1] === 'WeakSet' || IMMUTABLE_CLASSES.has(made[1]!))) return
      if (readonly) return
      if (made && (made[1] === 'Map' || made[1] === 'Set')) return void out.push({ name: name!, kind: 'collection', line })
      if (/^(\[\]|\{\})\s*(as\b.*)?$/.test(value.trim())) return void out.push({ name: name!, kind: 'collection', line })
      if (made) return void out.push({ name: name!, kind: 'instance', line })
      return
    }
    const field = /^\s+(?:(?:public|private|protected|declare|override)\s+)*static\s+(?!readonly\b|async\b|get\b|set\b)(#?[A-Za-z_$][\w$]*)\s*[!?]?\s*[:=]/.exec(text)
    if (field) out.push({ name: field[1]!, kind: 'static field', line })
  })
  return out
}

const STATE_SELF_TEST: readonly { readonly src: string; readonly expect: readonly string[] }[] = [
  { src: 'let counter = 0', expect: ['let counter'] },
  { src: 'export let hook: (() => void) | null = null', expect: ['let hook'] },
  { src: 'const cache = new Map<string, number>()', expect: ['collection cache'] },
  { src: 'const stack: Entry[] = []', expect: ['collection stack'] },
  { src: 'const seen = new Set(KEYS)', expect: ['collection seen'] },
  { src: 'class A {\n  static count = 0\n  private static #next: number = 1\n}', expect: ['static field count', 'static field #next'] },
  { src: 'export const edit = new ModalEdit()', expect: ['instance edit'] },
  {
    src: [
      "const KEYS: ReadonlySet<string> = new Set(['a'])",
      'const BY_ID = new Map(PAIRS) as ReadonlyMap<string, number>',
      'const owners = new WeakMap<object, number>()',
      'const marks = new WeakSet<Event>()',
      'const enc = new TextEncoder()',
      'const TABLE = { a: 1 }',
      'const LIST: readonly string[] = []',
      'class B {',
      '  static readonly N = 1',
      '  static make(): B {',
      '    let local = 0',
      '    return new B()',
      '  }',
      '  static async load(): Promise<void> {}',
      '}',
      '  const inner = new Map()',
    ].join('\n'),
    expect: [],
  },
]

function walk(dir: string, keep: (name: string) => boolean): string[] {
  return readdirSync(dir, { withFileTypes: true }).flatMap((e) => {
    if (e.name === 'node_modules' || e.name.startsWith('.')) return []
    const p = join(dir, e.name)
    if (e.isDirectory()) return walk(p, keep)
    return keep(e.name) ? [p] : []
  })
}

const bad: string[] = []
const notes: string[] = []
const rel = (file: string): string => relative(ROOT, file)

const sources = SOURCE_DIRS.flatMap((d) => walk(join(ROOT, d), (n) => /\.tsx?$/.test(n)))
const text = new Map(sources.map((f) => [rel(f), readFileSync(f, 'utf8')] as const))

const lineCount = (s: string): number => s.split('\n').length - (s.endsWith('\n') ? 1 : 0)
for (const [file, body] of text) {
  const n = lineCount(body)
  const cap = LONG_FILES[file]
  if (cap === undefined) {
    if (n > MAX_LINES) bad.push(`${file}: ${n} lines, over the ${MAX_LINES}-line limit (split it; LONG_FILES only shrinks)`)
  } else if (n > cap) bad.push(`${file}: ${n} lines, over its LONG_FILES cap of ${cap} (the cap only shrinks)`)
  else if (n <= MAX_LINES) bad.push(`${file}: ${n} lines, within the ${MAX_LINES}-line limit; remove it from LONG_FILES`)
  else if (n < cap) notes.push(`${file}: ${n} lines, its LONG_FILES cap ${cap} can come down`)
}
for (const file of Object.keys(LONG_FILES)) if (!text.has(file)) bad.push(`LONG_FILES: ${file} does not exist; remove the entry`)

const storage = new Map<string, number>()
for (const [file, body] of text) {
  if (!file.startsWith(PAGE) || TEST_FILE.test(file) || file === STORAGE_MODULE) continue
  const n = body.match(/\blocalStorage\b/g)?.length ?? 0
  if (n > 0) storage.set(file, n)
}
for (const [file, n] of storage) {
  const allowed = STORAGE_SITES[file] ?? 0
  if (n > allowed) bad.push(`${file}: ${n} uses of localStorage, ${allowed} allowed (go through ${STORAGE_SHORT}; STORAGE_SITES only shrinks)`)
  else if (n < allowed) notes.push(`${file}: ${n} uses of localStorage, its STORAGE_SITES entry ${allowed} can come down`)
}
for (const file of Object.keys(STORAGE_SITES)) if (!storage.has(file)) bad.push(`STORAGE_SITES: ${file} no longer uses localStorage; remove the entry`)

const SELF = fileURLToPath(import.meta.url)
const scripts = SCRIPT_DIRS.flatMap((d) => walk(join(ROOT, d), () => true)).filter((f) => f !== SELF)
for (const file of scripts) {
  const body = readFileSync(file, 'utf8')
  body.split('\n').forEach((line, i) => {
    if (line.includes('/Users/')) bad.push(`${rel(file)}:${i + 1}: a /Users/ home-directory path; resolve from the repository or an environment variable`)
  })
}

for (const [file, body] of text) {
  if (!file.startsWith('e2e/') || file.startsWith('e2e/lib/')) continue
  const m = E2E_HELPER.exec(body)
  if (m) bad.push(`${file}: defines its own ${m[1]}(); use e2e/lib/acdev.ts`)
}

for (const [i, t] of STATE_SELF_TEST.entries()) {
  const got = moduleState(t.src).map((f) => `${f.kind} ${f.name}`)
  if (JSON.stringify(got) !== JSON.stringify(t.expect)) bad.push(`module state self-test ${i + 1}: expected [${t.expect.join(', ')}], found [${got.join(', ')}]; the scanner is broken`)
}
const states = new Map<string, string>()
for (const [file, body] of text) {
  if (!STATE_DIRS.some((d) => file.startsWith(d)) || TEST_FILE.test(file)) continue
  for (const f of moduleState(body)) {
    const key = `${file} ${f.name}`
    if (states.has(key)) bad.push(`${file}:${f.line}: a second module-level \`${f.name}\`; MODULE_STATE keys must be unique`)
    states.set(key, `${file}:${f.line} (${f.kind})`)
  }
}
for (const [key, where] of states) {
  if (!(key in MODULE_STATE)) bad.push(`${where}: mutable module state \`${key.split(' ')[1]}\`; put it in its context object (ADR-012, docs/media-kernel.md §9; module scope holds immutable data only, MODULE_STATE only shrinks)`)
}
for (const key of Object.keys(MODULE_STATE)) if (!states.has(key)) bad.push(`MODULE_STATE: ${key} no longer matches anything; remove the entry`)

if (sources.length === 0 || scripts.length === 0) bad.push(`compared nothing (${sources.length} sources, ${scripts.length} scripts); the scanner is broken`)
if (bad.length > 0) {
  console.error(`rule check: ${bad.length} problems`)
  for (const line of bad) console.error(`  ${line}`)
  process.exit(1)
}
for (const line of notes) console.log(`  note: ${line}`)
const sites = [...storage.values()].reduce((a, b) => a + b, 0)
console.log(
  `rule check: ok, ${text.size} sources and ${scripts.length} scripts; ${Object.keys(LONG_FILES).length} files over ${MAX_LINES} lines at their caps, ` +
    `${sites} localStorage uses in ${storage.size} files outside ${STORAGE_SHORT}, no home-directory paths, no private acdev clients in e2e/, ` +
    `${states.size} module-state entries in MODULE_STATE (${STATE_SELF_TEST.length} scanner self-tests)`,
)

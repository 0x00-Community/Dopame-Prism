import { readdirSync, readFileSync } from 'node:fs'
import { dirname, join, relative } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const PAGE = 'apps/editor-ui/src/'
const SOURCE_DIRS = ['apps/editor-ui/src', 'apps/editor-backend', 'e2e', 'tools', 'packages/contracts']
const SCRIPT_DIRS = ['e2e', 'tools']
const TEST_FILE = /\.test\.tsx?$/

const MAX_LINES = 600

const LONG_FILES: Readonly<Record<string, number>> = {
  'apps/editor-ui/src/render/gpu/engine.ts': 2156,
  'apps/editor-ui/src/ui/options/optionsBar.tsx': 1254,
  'apps/editor-ui/src/session/session.ts': 1141,
  'apps/editor-ui/src/render/cpu/display.ts': 1010,
  'apps/editor-ui/src/ui/widgets/adjustControls.tsx': 994,
  'apps/editor-ui/src/ui/widgets/widgets.tsx': 954,
  'apps/editor-ui/src/state/store.ts': 933,
  'apps/editor-ui/src/ui/app/menus.ts': 909,
  'apps/editor-ui/src/model/types.ts': 900,
  'apps/editor-ui/src/render/gpu/atlas.ts': 873,
  'apps/editor-ui/src/ui/dialogs/filters/gallery.tsx': 782,
  'apps/editor-ui/src/render/gpu/shaders/filter.ts': 766,
  'apps/editor-ui/src/ui/dialogs/layerStyle.tsx': 722,
  'e2e/parity-cases.ts': 706,
  'apps/editor-ui/src/ui/panels/layers.tsx': 695,
  'apps/editor-ui/src/model/ops.ts': 692,
}

const STORAGE_MODULE = 'apps/editor-ui/src/platform/storage.ts'
const STORAGE_SHORT = STORAGE_MODULE.slice(PAGE.length)

const STORAGE_SITES: Readonly<Record<string, number>> = {
  'apps/editor-ui/src/actions/textStyles.ts': 2,
  'apps/editor-ui/src/actions/toolPresets.ts': 2,
  'apps/editor-ui/src/platform/legacyStorage.ts': 2,
  'apps/editor-ui/src/platform/prefs.ts': 2,
  'apps/editor-ui/src/platform/toolbarPrefs.ts': 4,
  'apps/editor-ui/src/state/dialogMemory.ts': 1,
  'apps/editor-ui/src/state/presets/brushPresets.ts': 2,
  'apps/editor-ui/src/state/presets/brushTips.ts': 2,
  'apps/editor-ui/src/state/presets/customShapes.ts': 2,
  'apps/editor-ui/src/state/presets/gradientPresets.ts': 2,
  'apps/editor-ui/src/state/presets/macroStore.ts': 3,
  'apps/editor-ui/src/state/presets/workspaces.ts': 2,
  'apps/editor-ui/src/ui/app/shortcuts.ts': 2,
  'apps/editor-ui/src/ui/panels/glyphs.tsx': 2,
  'apps/editor-ui/src/ui/widgets/widgets.tsx': 4,
}

const E2E_HELPER = /^\s*(?:async\s+)?function\s+(cli|page)\s*[<(]/m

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
    `${sites} localStorage uses in ${storage.size} files outside ${STORAGE_SHORT}, no home-directory paths, no private acdev clients in e2e/`,
)

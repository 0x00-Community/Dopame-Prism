import { readdirSync, readFileSync } from 'node:fs'
import { dirname, join, relative } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const SOURCE_DIRS = ['apps/editor-ui/src', 'apps/editor-backend', 'e2e', 'tools', 'packages/contracts']
const TEST_FILE = /\.test\.tsx?$/

const TEST_REFERENCES = new Set<string>([
  'apps/editor-ui/src/paint/removeHole.ts clipHole',
  'apps/editor-ui/src/model/viewXf.ts sharpWeight',
  'apps/editor-ui/src/model/blendIf.ts blendIfGray',
])

const DECLARATION = /^export\s+(?:declare\s+)?(?:async\s+)?(?:function\*?|const|let|var|class|abstract\s+class|interface|type|enum)\s+([A-Za-z_$][\w$]*)/gm
const LIST = /^export\s+(?:type\s+)?\{([^}]*)\}(?!\s*from)/gm
const IDENTIFIER = /[A-Za-z_$][\w$]*/g

function walk(dir: string): string[] {
  return readdirSync(dir, { withFileTypes: true }).flatMap((e) => {
    if (e.name === 'node_modules' || e.name.startsWith('.')) return []
    const p = join(dir, e.name)
    if (e.isDirectory()) return walk(p)
    return /\.tsx?$/.test(e.name) ? [p] : []
  })
}

function counts(text: string): Map<string, number> {
  const out = new Map<string, number>()
  for (const m of text.matchAll(IDENTIFIER)) out.set(m[0], (out.get(m[0]) ?? 0) + 1)
  return out
}

const SELF = fileURLToPath(import.meta.url)
const files = SOURCE_DIRS.flatMap((d) => walk(join(ROOT, d)))
  .filter((f) => f !== SELF)
  .map((f) => {
    const text = readFileSync(f, 'utf8')
    return { file: relative(ROOT, f), text, test: TEST_FILE.test(f), ids: counts(text) }
  })

const usedBy = new Map<string, number>()
for (const f of files) if (!f.test) for (const id of f.ids.keys()) usedBy.set(id, (usedBy.get(id) ?? 0) + 1)

const dead: string[] = []
const local: string[] = []
const seen = new Set<string>()
let exported = 0
for (const f of files) {
  if (f.test) continue
  const names = new Map<string, number>()
  for (const m of f.text.matchAll(DECLARATION)) names.set(m[1]!, (names.get(m[1]!) ?? 0) + 1)
  for (const m of f.text.matchAll(LIST)) {
    for (const part of m[1]!.split(',')) {
      const name = part.trim().replace(/^type\s+/, '').split(/\s+as\s+/).pop()?.trim()
      if (name) names.set(name, (names.get(name) ?? 0) + 1)
    }
  }
  for (const [name, declared] of names) {
    exported++
    const elsewhere = (usedBy.get(name) ?? 0) - 1 > 0
    if (elsewhere) continue
    const key = `${f.file} ${name}`
    if ((f.ids.get(name) ?? 0) > declared) {
      local.push(key)
      continue
    }
    if (TEST_REFERENCES.has(key)) seen.add(key)
    else dead.push(key)
  }
}

const stale = [...TEST_REFERENCES].filter((k) => !seen.has(k))
if (exported === 0) dead.push('compared 0 exports; the scanner is broken')
if (dead.length > 0 || stale.length > 0) {
  if (dead.length > 0) console.error(`export check: ${dead.length} exports nothing outside tests uses (delete them, or keep a documented reference in TEST_REFERENCES)`)
  for (const line of dead.sort()) console.error(`  ${line}`)
  if (stale.length > 0) console.error(`export check: ${stale.length} stale TEST_REFERENCES entries (now used, or gone; the list only shrinks)`)
  for (const line of stale) console.error(`  ${line}`)
  process.exit(1)
}
console.log(
  `export check: ok, ${exported} exports in ${files.filter((f) => !f.test).length} files; ${TEST_REFERENCES.size} test-only references kept, ` +
    `${local.length} exports used only in their own file (could drop \`export\`)`,
)

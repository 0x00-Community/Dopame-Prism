import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const SRC = join(ROOT, 'apps', 'editor-ui', 'src')
const DOCS = join(ROOT, 'docs')
const HISTORY = new Set(['milestones.md'])
const BUILD_OUTPUTS = ['native/build', 'public']

const REPO_PATH = /(?<![\w./~-])(?:apps|native|tools|e2e|packages)\/[\w.*/-]*[\w*/]/g
const SPAN = /`([^`\n]+)`/g
const PAGE_SPAN = /^[a-z][\w-]*\/[\w.*/-]*$/
const PAGE_FILE = /\.(?:tsx?|css|wgsl|json)$|\/\*?$/
const PAGE_BASES: Readonly<Record<string, readonly string[]>> = {
  'page.md': [SRC],
  'gpu.md': [SRC, join(SRC, 'render', 'gpu')],
  'commands.md': [SRC],
  'architecture.md': [SRC],
}

function isDir(path: string): boolean {
  try {
    return statSync(path).isDirectory()
  } catch {
    return false
  }
}

function matches(base: string, segments: readonly string[]): boolean {
  if (segments.length === 0) return true
  const [head, ...rest] = segments
  if (head === undefined || head === '' || head === '.') return matches(base, rest)
  if (!head.includes('*')) {
    const next = join(base, head)
    return existsSync(next) && (rest.length === 0 || isDir(next)) && matches(next, rest)
  }
  if (!isDir(base)) return false
  const pattern = new RegExp(`^${head.split('*').map((p) => p.replace(/[.+?^${}()|[\]\\]/g, '\\$&')).join('.*')}$`)
  return readdirSync(base).some((name) => pattern.test(name) && matches(join(base, name), rest))
}

function clean(path: string): string {
  return path.replace(/:\d[\d,-]*$/, '').replace(/[.,;:]+$/, '')
}

function resolves(bases: readonly string[], path: string): boolean {
  return bases.some((base) => matches(base, path.split('/')))
}

interface Finding {
  readonly doc: string
  readonly line: number
  readonly path: string
}

function scan(doc: string, text: string): { checked: number; missing: Finding[] } {
  const missing: Finding[] = []
  let checked = 0
  const pageBases = PAGE_BASES[doc]
  text.split('\n').forEach((line, i) => {
    const seen = new Set<string>()
    for (const m of line.matchAll(REPO_PATH)) {
      const path = clean(m[0])
      if (seen.has(path) || /[<>{}…$]/.test(path)) continue
      seen.add(path)
      if (BUILD_OUTPUTS.some((out) => path === out || path.startsWith(`${out}/`))) continue
      checked++
      if (!resolves([ROOT], path)) missing.push({ doc, line: i + 1, path })
    }
    if (!pageBases) return
    for (const m of line.matchAll(SPAN)) {
      const span = clean(m[1]!.trim())
      if (!PAGE_SPAN.test(span) || !PAGE_FILE.test(span) || seen.has(span)) continue
      if (/^(?:apps|native|tools|e2e|packages)\//.test(span) || BUILD_OUTPUTS.some((out) => span.startsWith(`${out}/`))) continue
      seen.add(span)
      checked++
      if (!resolves(pageBases, span)) missing.push({ doc, line: i + 1, path: span })
    }
  })
  return { checked, missing }
}

const docs = [
  ...readdirSync(DOCS)
    .filter((name) => name.endsWith('.md') && !HISTORY.has(name))
    .map((name) => ({ name, file: join(DOCS, name) })),
  { name: 'AGENTS.md', file: join(ROOT, 'AGENTS.md') },
]

let checked = 0
const missing: Finding[] = []
for (const doc of docs) {
  const result = scan(doc.name, readFileSync(doc.file, 'utf8'))
  checked += result.checked
  missing.push(...result.missing)
}

if (checked === 0) {
  console.error('docs path check: compared 0 paths; the scanner is broken')
  process.exit(1)
}
if (missing.length > 0) {
  console.error(`docs path check: ${missing.length} of ${checked} source paths do not exist`)
  for (const f of missing) console.error(`  ${f.doc}:${f.line}  ${f.path}`)
  process.exit(1)
}
console.log(`docs path check: ok, ${checked} source paths in ${docs.length} docs exist`)

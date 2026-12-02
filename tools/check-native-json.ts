import { existsSync, readdirSync, readFileSync } from 'node:fs'
import { dirname, join, relative } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const NATIVE = join(ROOT, 'native')
const INCLUDE = join(NATIVE, 'include')
const THIRD_PARTY = join(NATIVE, 'third_party')
const JSON_HEADER = join(THIRD_PARTY, 'json.hpp')

const BELOW_DOCUMENT = ['base', 'model', 'operators', 'assets', 'text', 'color', 'scheduler', 'host']

const JSON_FILES: readonly string[] = [
  'native/include/editor/base/json_types.hpp',
  'native/src/assets/psd/psd_descriptor_internal.hpp',
  'native/src/assets/psd/psd_descriptor.cpp',
]

const INCLUDE_LINE = /^\s*#\s*include\s*([<"])([^>"]+)[>"]/gm

function walk(dir: string): string[] {
  if (!existsSync(dir)) return []
  return readdirSync(dir, { withFileTypes: true }).flatMap((e) => {
    if (e.name.startsWith('.')) return []
    const p = join(dir, e.name)
    if (e.isDirectory()) return walk(p)
    return /\.(hpp|cpp|h)$/.test(e.name) ? [p] : []
  })
}

const rel = (file: string): string => relative(ROOT, file)

function resolve(from: string, quote: string, name: string): string | null {
  if (name.includes('nlohmann')) return JSON_HEADER
  const candidates = quote === '"' ? [join(dirname(from), name), join(INCLUDE, name), join(THIRD_PARTY, name)] : [join(INCLUDE, name), join(THIRD_PARTY, name)]
  return candidates.find((c) => existsSync(c)) ?? null
}

const includes = new Map<string, string[]>()
function includesOf(file: string): string[] {
  let out = includes.get(file)
  if (out) return out
  out = []
  for (const m of readFileSync(file, 'utf8').matchAll(INCLUDE_LINE)) {
    const target = resolve(file, m[1]!, m[2]!)
    if (target) out.push(target)
  }
  includes.set(file, out)
  return out
}

function jsonChain(file: string): string[] | null {
  const seen = new Set<string>([file])
  const queue: string[][] = [[file]]
  while (queue.length > 0) {
    const path = queue.shift()!
    for (const next of includesOf(path[path.length - 1]!)) {
      if (next === JSON_HEADER) return [...path, next]
      if (seen.has(next) || next.startsWith(THIRD_PARTY)) continue
      seen.add(next)
      queue.push([...path, next])
    }
  }
  return null
}

const guarded = BELOW_DOCUMENT.flatMap((d) => [...walk(join(INCLUDE, 'editor', d)), ...walk(join(NATIVE, 'src', d))])
const bad: string[] = []
const allowed = new Set<string>()
for (const file of guarded) {
  const chain = jsonChain(file)
  if (!chain) continue
  if (JSON_FILES.includes(rel(file))) {
    allowed.add(rel(file))
    continue
  }
  bad.push(`${rel(file)}: reaches JSON through ${chain.slice(1).map(rel).join(' -> ')} (parse JSON in document/ and pass structs down)`)
}
for (const file of JSON_FILES) if (!allowed.has(file)) bad.push(`JSON_FILES: ${file} no longer reaches JSON or does not exist; remove the entry`)

if (guarded.length === 0) bad.push('compared nothing (0 native files below document/); the scanner is broken')
if (bad.length > 0) {
  console.error(`native JSON check: ${bad.length} problems`)
  for (const line of bad) console.error(`  ${line}`)
  process.exit(1)
}
console.log(
  `native JSON check: ok, ${guarded.length} files in ${BELOW_DOCUMENT.join(', ')}; only the ${JSON_FILES.length} files in JSON_FILES reach json.hpp`,
)

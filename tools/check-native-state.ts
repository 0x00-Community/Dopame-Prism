import { readdirSync, readFileSync } from 'node:fs'
import { dirname, join, relative } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const DIRS = ['native/src', 'native/include']
const SOURCE = /\.(cpp|hpp|h|cc)$/

type Category = 'process allocator' | 'shared immutable tile' | 'per-thread scratch' | 'thread routing'

interface Allowed {
  readonly category: Category
  readonly count: number
}

const NATIVE_STATE: Readonly<Record<string, Allowed>> = {
  'native/src/base/memory.cpp cache': { category: 'process allocator', count: 1 },
  'native/src/base/scratch.cpp registry_mutex': { category: 'process allocator', count: 1 },
  'native/src/base/scratch.cpp registry_head': { category: 'process allocator', count: 1 },
  'native/src/operators/selection/mask.cpp mutex': { category: 'shared immutable tile', count: 1 },
  'native/src/operators/selection/mask.cpp tiles': { category: 'shared immutable tile', count: 1 },
  'native/src/scheduler/thread_pool.cpp tl_inside_pool': { category: 'thread routing', count: 1 },
  'native/src/scheduler/thread_pool.cpp tl_interrupt': { category: 'thread routing', count: 1 },
  'native/src/scheduler/thread_pool.cpp tl_redirected': { category: 'thread routing', count: 1 },
  'native/src/scheduler/thread_pool.cpp tl_redirect': { category: 'thread routing', count: 1 },
  'native/src/document/psd/psd_smart.cpp nesting': { category: 'thread routing', count: 1 },
  'native/src/operators/geometry/transform.cpp tx': { category: 'per-thread scratch', count: 1 },
  'native/src/operators/geometry/transform.cpp ty': { category: 'per-thread scratch', count: 1 },
  'native/src/operators/selection/mask_transform.cpp tx_taps': { category: 'per-thread scratch', count: 1 },
  'native/src/operators/selection/mask_transform.cpp ty_taps': { category: 'per-thread scratch', count: 1 },
  'native/src/operators/style/effects.cpp s': { category: 'per-thread scratch', count: 2 },
}

const SCRATCH_CLASS = /^thread_local\s+(?:editor::)?ScratchBuffer\b/

type Scope = 'namespace' | 'function'

interface Found {
  readonly name: string
  readonly scope: Scope
  readonly threadLocal: boolean
  readonly text: string
  readonly line: number
}

function blank(src: string): string {
  let out = ''
  let i = 0
  const n = src.length
  const keep = (s: string) => s.replace(/[^\n]/g, ' ')
  while (i < n) {
    const c = src[i]!
    const next = src[i + 1]
    if (c === '/' && next === '/') {
      const end = src.indexOf('\n', i)
      const stop = end < 0 ? n : end
      out += keep(src.slice(i, stop))
      i = stop
    } else if (c === '/' && next === '*') {
      const end = src.indexOf('*/', i + 2)
      const stop = end < 0 ? n : end + 2
      out += keep(src.slice(i, stop))
      i = stop
    } else if (c === 'R' && next === '"' && !/\w/.test(src[i - 1] ?? '')) {
      const open = src.indexOf('(', i)
      const delim = src.slice(i + 2, open)
      const end = src.indexOf(`)${delim}"`, open)
      const stop = end < 0 ? n : end + delim.length + 2
      out += `R"${keep(src.slice(i + 2, stop - 1))}"`
      i = stop
    } else if (c === '"' || (c === "'" && !/[0-9a-fA-F]/.test(src[i - 1] ?? ''))) {
      let j = i + 1
      while (j < n && src[j] !== c && src[j] !== '\n') j += src[j] === '\\' ? 2 : 1
      out += c + keep(src.slice(i + 1, j)) + (j < n && src[j] === c ? c : '')
      i = j < n && src[j] === c ? j + 1 : j
    } else if (c === '#' && /(^|\n)[ \t]*$/.test(out)) {
      let j = i
      while (j < n && src[j] !== '\n') j += src[j] === '\\' && src[j + 1] === '\n' ? 2 : 1
      out += keep(src.slice(i, j))
      i = j
    } else {
      out += c
      i++
    }
  }
  return out
}

function topLevel(text: string, ch: string): number {
  let depth = 0
  for (let i = 0; i < text.length; i++) {
    const c = text[i]!
    if (c === '(' || c === '[' || c === '<') depth++
    else if (c === ')' || c === ']' || c === '>') depth = Math.max(0, depth - 1)
    else if (c === ch && depth === 0) return i
  }
  return -1
}

const SKIP = /^(using|typedef|namespace|friend|static_assert|extern|template|enum|class|struct|union|return|goto|case|default|public|private|protected|operator)\b/
const QUALIFIERS = /^(?:(?:static|inline|thread_local|mutable|volatile|alignas\([^)]*\))\s+)*/

function isFunction(decl: string): boolean {
  if (/\boperator\b/.test(decl)) return true
  const paren = decl.indexOf('(')
  if (paren < 0) return false
  const eq = topLevel(decl, '=')
  return eq < 0 || paren < eq
}

function declared(decl: string): string | null {
  const eq = topLevel(decl, '=')
  let head = (eq < 0 ? decl : decl.slice(0, eq)).trim()
  head = head.replace(/\{[^]*$/, '').trim()
  while (/\[[^\]]*\]\s*$/.test(head)) head = head.replace(/\[[^\]]*\]\s*$/, '').trim()
  const m = /([A-Za-z_]\w*)\s*$/.exec(head)
  return m ? m[1]! : null
}

function mutable(decl: string): boolean {
  const eq = topLevel(decl, '=')
  let head = eq < 0 ? decl : decl.slice(0, eq)
  while (/<[^<>]*>/.test(head)) head = head.replace(/<[^<>]*>/g, ' ')
  return !/\b(const|constexpr)\b/.test(head)
}

function scanNative(src: string): Found[] {
  const text = blank(src)
  const found: Found[] = []
  const stack: ('namespace' | 'class' | 'function' | 'init')[] = []
  let buf = ''
  let start = 0
  let line = 1
  const scope = () => stack[stack.length - 1] ?? 'namespace'
  const clean = () => buf.replace(/\s+/g, ' ').replace(/^(?:(?:public|private|protected)\s*:\s*)+/, '').trim()
  const record = (decl: string, where: Scope) => {
    if (!mutable(decl)) return
    const name = declared(decl)
    if (name) found.push({ name, scope: where, threadLocal: /\bthread_local\b/.test(decl), text: decl, line: start })
  }
  const statement = (decl: string, opening: boolean) => {
    const s = scope()
    if (s === 'function') {
      if (/^(static|thread_local)\b/.test(decl)) record(decl, 'function')
      return
    }
    if (s === 'init' || decl === '' || SKIP.test(decl)) return
    if (s === 'class') {
      if (/^(?=[^=]*\bstatic\b)(?=[^=]*\binline\b)/.test(decl) && !isFunction(decl.replace(QUALIFIERS, ''))) record(decl, 'namespace')
      return
    }
    if (isFunction(decl)) return
    if (!opening && !/\s/.test(decl.replace(QUALIFIERS, ''))) return
    record(decl, 'namespace')
  }
  let parens = 0
  const held: number[] = []
  for (let i = 0; i < text.length; i++) {
    const c = text[i]!
    if (c === '\n') line++
    if (c === '(') parens++
    else if (c === ')') parens = Math.max(0, parens - 1)
    const outer = scope() === 'namespace' || scope() === 'class'
    if (parens > 0 && outer && c !== '(') {
      buf += c
    } else if (c === '{') {
      const decl = clean()
      const s = scope()
      let next: (typeof stack)[number]
      if (s === 'function' || s === 'init') {
        next = s === 'function' && /^(static|thread_local)\b/.test(decl) ? 'init' : s
        if (s === 'function') statement(decl, true)
      } else if (/(^|\s)(namespace\b[^;(){}]*|extern\s*""\s*)$/.test(decl) || /^namespace\b/.test(decl)) next = 'namespace'
      else if (/\b(class|struct|union|enum)\b[^;(){}=]*$/.test(decl) && !/\)\s*$/.test(decl)) next = 'class'
      else if (decl === '' || isFunction(decl) || SKIP.test(decl)) next = 'function'
      else {
        statement(decl, true)
        next = 'init'
      }
      stack.push(next)
      held.push(parens)
      parens = 0
      buf = ''
      start = line
    } else if (c === '}') {
      stack.pop()
      parens = held.pop() ?? 0
      buf = ''
      start = line
    } else if (c === ';') {
      statement(clean(), false)
      buf = ''
      start = line
    } else {
      if (buf.trim() === '' && !/\s/.test(c)) start = line
      buf += c
    }
  }
  return found
}

const SELF_TEST: readonly { readonly src: string; readonly expect: readonly string[] }[] = [
  { src: 'namespace a {\nint counter = 0;\n}', expect: ['namespace counter'] },
  { src: 'namespace {\nstd::mutex registry_mutex;\nSlot *head = nullptr;\n}', expect: ['namespace registry_mutex', 'namespace head'] },
  { src: 'void f() {\n  static std::vector<int> cache;\n  static Foo foo{1, 2};\n  thread_local Taps tx;\n}', expect: ['function cache', 'function foo', 'function tx'] },
  { src: 'void h() {\n  thread_local ScratchBuffer<const std::uint8_t *> rows;\n  static const std::vector<const char *> names;\n}', expect: ['function rows'] },
  { src: 'void g(Pool &pool) {\n  pool.run(4, [&](int i) {\n    thread_local Scratch s;\n    use(s, i);\n  });\n}', expect: ['function s'] },
  { src: 'namespace b {\nthread_local int depth = 0;\nint table[4] = {1, 2, 3, 4};\n}', expect: ['namespace depth', 'namespace table'] },
  { src: 'struct S {\n  static inline int made = 0;\n  static int count();\n};', expect: ['namespace made'] },
  {
    src: [
      'namespace c {',
      'constexpr int kMax = 4;',
      'const std::string kName = "x; static int y = 0;";',
      'static const char *const kNames[] = {"a", "b"};',
      'int twice(int v);',
      'void write(const std::vector<int> &extra = {}, int depth = 8);',
      'int twice(int v) {',
      '  static const int k = 2;',
      '  static constexpr std::array<int, 2> t = {1, 2};',
      '  int local = v;',
      '  auto lambda = [&](int q) { return q * k; };',
      '  return lambda(local);',
      '}',
      'struct Point {',
      '  int x = 0;',
      '  static Point origin();',
      '  Point &operator=(const Point &) = default;',
      '};',
      'Widget::Widget() : a_{1}, b_(2) {',
      '  static_cast<void>(a_);',
      '}',
      'using Map = std::map<int, int>;',
      'extern int defined_elsewhere;',
      '}',
    ].join('\n'),
    expect: [],
  },
]

const failures: string[] = []
for (const [i, t] of SELF_TEST.entries()) {
  const got = scanNative(t.src).map((f) => `${f.scope} ${f.name}`)
  if (JSON.stringify(got) !== JSON.stringify(t.expect)) failures.push(`self-test ${i + 1}: expected [${t.expect.join(', ')}], found [${got.join(', ')}]`)
}
if (failures.length > 0) {
  console.error('native state check: the scanner is broken')
  for (const f of failures) console.error(`  ${f}`)
  process.exit(1)
}

function walk(dir: string): string[] {
  return readdirSync(dir, { withFileTypes: true }).flatMap((e) => {
    const p = join(dir, e.name)
    if (e.isDirectory()) return walk(p)
    return SOURCE.test(e.name) ? [p] : []
  })
}

const files = DIRS.flatMap((d) => walk(join(ROOT, d)))
const seen = new Map<string, Found[]>()
let scratch = 0
for (const file of files) {
  const rel = relative(ROOT, file)
  for (const f of scanNative(readFileSync(file, 'utf8'))) {
    if (f.threadLocal && SCRATCH_CLASS.test(f.text.replace(/^static\s+/, ''))) {
      scratch++
      continue
    }
    const key = `${rel} ${f.name}`
    seen.set(key, [...(seen.get(key) ?? []), { ...f, text: `${rel}:${f.line}` }])
  }
}

const bad: string[] = []
for (const [key, list] of seen) {
  const allowed = NATIVE_STATE[key]
  const where = list.map((f) => f.text).join(', ')
  const what = list[0]!.threadLocal ? 'thread_local' : list[0]!.scope === 'function' ? 'function-local static' : 'namespace-scope variable'
  if (!allowed) bad.push(`${where}: mutable ${what} \`${key.split(' ')[1]}\`; move it into a Kernel, Document or Readers member (docs/media-kernel.md §9), NATIVE_STATE only shrinks`)
  else if (list.length > allowed.count) bad.push(`${where}: ${list.length} mutable \`${key.split(' ')[1]}\`, NATIVE_STATE allows ${allowed.count} (the list only shrinks)`)
  else if (list.length < allowed.count) bad.push(`NATIVE_STATE: ${key} allows ${allowed.count} but ${list.length} remain; lower the count`)
}
for (const key of Object.keys(NATIVE_STATE)) if (!seen.has(key)) bad.push(`NATIVE_STATE: ${key} no longer matches anything; remove the entry`)
if (files.length === 0 || scratch === 0) bad.push(`compared nothing (${files.length} files, ${scratch} scratch buffers); the scanner is broken`)

if (bad.length > 0) {
  console.error(`native state check: ${bad.length} problems`)
  for (const line of bad) console.error(`  ${line}`)
  process.exit(1)
}
const by = new Map<Category, number>()
for (const a of Object.values(NATIVE_STATE)) by.set(a.category, (by.get(a.category) ?? 0) + a.count)
console.log(
  `native state check: ok, ${files.length} files, ${SELF_TEST.length} scanner self-tests; ${Object.keys(NATIVE_STATE).length} NATIVE_STATE entries for ` +
    `${[...by.values()].reduce((x, y) => x + y, 0)} variables (${[...by].map(([c, n]) => `${n} ${c}`).join(', ')}), ${scratch} thread_local ScratchBuffer allowed by category`,
)

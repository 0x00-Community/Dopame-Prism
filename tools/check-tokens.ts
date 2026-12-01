import { readFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const CSS = join(dirname(fileURLToPath(import.meta.url)), '..', 'apps', 'editor-ui', 'src', 'styles', 'app.css')

const TEXT_MINIMUMS: readonly { readonly token: string; readonly min: number; readonly on: readonly string[] }[] = [
  { token: 'text-strong', min: 4.0, on: ['chrome', 'panel', 'surface', 'tab-strip', 'field', 'well', 'row-selected', 'hover'] },
  { token: 'text', min: 4.0, on: ['chrome', 'panel', 'surface', 'tab-strip', 'field', 'well', 'row-selected', 'hover'] },
  { token: 'icon', min: 4.0, on: ['chrome', 'panel', 'surface', 'tab-strip', 'field', 'well', 'row-selected', 'hover'] },
  { token: 'text-soft', min: 2.5, on: ['chrome', 'panel', 'surface', 'tab-strip', 'field', 'well'] },
  { token: 'text-dim', min: 2.5, on: ['chrome', 'panel', 'surface', 'tab-strip', 'field', 'well', 'row-selected'] },
  { token: 'text-faint', min: 2.0, on: ['chrome', 'panel', 'surface', 'tab-strip', 'field', 'well'] },
  { token: 'text-on-accent', min: 4.0, on: ['accent'] },
]

interface Block {
  readonly name: string
  readonly tokens: Map<string, string>
  readonly first: number
  readonly last: number
}

function tokenBlocks(css: string): readonly Block[] {
  const blocks: Block[] = []
  for (const m of css.matchAll(/^:root(?:\[data-(theme|ui-font)='([a-zA-Z]+)'\])? \{$/gm)) {
    const start = m.index
    const end = css.indexOf('}', start)
    const tokens = new Map<string, string>()
    for (const t of css.slice(start, end).matchAll(/--([a-z0-9-]+):\s*([^;]+);/g)) tokens.set(t[1]!, t[2]!.trim())
    const name = m[1] ? `${m[1]} ${m[2]}` : 'root'
    blocks.push({ name, tokens, first: css.slice(0, start).split('\n').length, last: css.slice(0, end).split('\n').length })
  }
  if (blocks[0]?.name !== 'root') throw new Error(`${CSS}: the first token block must be :root`)
  return blocks
}

function hexRgb(value: string): readonly [number, number, number] {
  const m = /^#([0-9a-f]{6})$/i.exec(value)
  if (!m) throw new Error(`not a #rrggbb colour: ${value}`)
  const n = parseInt(m[1]!, 16)
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255]
}

function luminance(value: string): number {
  const lin = (c: number) => {
    const s = c / 255
    return s <= 0.04045 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4
  }
  const [r, g, b] = hexRgb(value)
  return 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b)
}

export function contrast(a: string, b: string): number {
  const la = luminance(a)
  const lb = luminance(b)
  return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05)
}

const css = readFileSync(CSS, 'utf8')
const blocks = tokenBlocks(css)
const root = blocks[0]!
const failures: string[] = []
const lines: string[] = []
const themes = [root, ...blocks.filter((b) => b.name.startsWith('theme '))]

for (const block of blocks.slice(1)) {
  for (const name of block.tokens.keys()) if (!root.tokens.has(name)) failures.push(`${block.name}: --${name} is not defined in :root`)
}

for (const theme of themes) {
  const tokens = new Map([...root.tokens, ...theme.tokens])
  for (const rule of TEXT_MINIMUMS) {
    const fg = tokens.get(rule.token)
    if (!fg) {
      failures.push(`--${rule.token} is not defined in :root`)
      continue
    }
    for (const bgName of rule.on) {
      const bg = tokens.get(bgName)
      if (!bg) {
        failures.push(`--${bgName} is not defined in :root`)
        continue
      }
      const ratio = contrast(fg, bg)
      lines.push(`  ${theme.name}: --${rule.token} on --${bgName}: ${ratio.toFixed(2)} (min ${rule.min.toFixed(1)})`)
      if (ratio < rule.min) failures.push(`${theme.name}: --${rule.token} ${fg} on --${bgName} ${bg}: contrast ${ratio.toFixed(2)} < ${rule.min.toFixed(1)}`)
    }
  }
}

css.split('\n').forEach((row, i) => {
  if (blocks.some((b) => i + 1 >= b.first && i + 1 <= b.last)) return
  if (/#[0-9a-f]{3,8}\b|rgba?\(|hsla?\(|:\s*(white|black)\s*;/i.test(row)) failures.push(`app.css:${i + 1}: raw colour outside the token blocks: ${row.trim()}`)
})

if (process.argv.includes('--verbose')) console.log(lines.join('\n'))
if (failures.length) {
  console.error(`token check: ${failures.length} problem(s)\n${failures.map((f) => `  ${f}`).join('\n')}`)
  process.exit(1)
}
console.log(
  `token check: ok, ${root.tokens.size} tokens, ${themes.length} themes, ${lines.length} text/background pairs meet their contrast minimum, ` +
    'no raw colours outside the token blocks',
)

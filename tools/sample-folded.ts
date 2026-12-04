import { readFileSync, writeFileSync } from 'node:fs'

const [input, output] = process.argv.slice(2)
if (!input || !output) {
  console.error('usage: bun tools/sample-folded.ts <in.sample.txt> <out.folded>')
  process.exit(2)
}

const LINE = /^( {4}[ +!:|]*?)(\d+) (.*)$/

function frame(text: string): string {
  const lib = /\(in ([^)]+)\)/.exec(text)?.[1]
  const name = text
    .replace(/\s+\(in [^)]+\).*$/, '')
    .replace(/\s+\[0x[0-9a-f,.]+\]$/, '')
    .replace(/;/g, ':')
    .trim()
  return lib ? `${lib.replace(/\.dylib$/, '')}\`${name}` : name
}

const stack: { depth: number; name: string; count: number; children: number }[] = []
const folded = new Map<string, number>()
let total = 0

function pop(depth: number): void {
  while (stack.length > 0 && stack.at(-1)!.depth >= depth) {
    const top = stack.pop()!
    const self = top.count - top.children
    if (self > 0) {
      const key = [...stack.map((f) => f.name), top.name].join(';')
      folded.set(key, (folded.get(key) ?? 0) + self)
      total += self
    }
  }
}

let inGraph = false
for (const line of readFileSync(input, 'utf8').split('\n')) {
  if (line.startsWith('Call graph:')) {
    inGraph = true
    continue
  }
  if (!inGraph) continue
  const match = LINE.exec(line)
  if (!match) {
    if (line.trim() === '' || line.startsWith('Total number')) {
      pop(0)
      inGraph = false
    }
    continue
  }
  const depth = (match[1]!.length - 4) / 2
  const count = Number(match[2])
  pop(depth)
  if (stack.length > 0) stack.at(-1)!.children += count
  stack.push({ depth, name: frame(match[3]!), count, children: 0 })
}
pop(0)

writeFileSync(output, [...folded].map(([key, n]) => `${key} ${n}`).join('\n') + '\n')
console.log(`${folded.size} stacks, ${total} samples`)

import { readFileSync, writeFileSync } from 'node:fs'

interface Node {
  id: number
  callFrame: { functionName: string; url: string; lineNumber: number }
  children?: number[]
}

interface Profile {
  nodes: Node[]
  samples: number[]
  timeDeltas: number[]
}

const [input, output] = process.argv.slice(2)
if (!input || !output) {
  console.error('usage: bun tools/cpuprofile-folded.ts <in.cpuprofile> <out.folded>')
  process.exit(2)
}

const profile = JSON.parse(readFileSync(input, 'utf8')) as Profile
const byId = new Map(profile.nodes.map((n) => [n.id, n]))
const parent = new Map<number, number>()
for (const n of profile.nodes) for (const c of n.children ?? []) parent.set(c, n.id)

function label(n: Node): string {
  const file = n.callFrame.url.split('/').pop() || '(native)'
  const name = n.callFrame.functionName || '(anonymous)'
  return `${name} ${file}:${n.callFrame.lineNumber + 1}`.replace(/;/g, ',')
}

const weights = new Map<number, number>()
profile.samples.forEach((id, i) => weights.set(id, (weights.get(id) ?? 0) + (profile.timeDeltas[i] ?? 0)))

const lines: string[] = []
for (const [id, micros] of weights) {
  const stack: string[] = []
  for (let cur: number | undefined = id; cur !== undefined; cur = parent.get(cur)) {
    const node = byId.get(cur)
    if (node && node.callFrame.functionName !== '(root)') stack.push(label(node))
  }
  if (micros > 0) lines.push(`${stack.reverse().join(';') || '(root)'} ${Math.round(micros)}`)
}
writeFileSync(output, lines.join('\n') + '\n')
console.log(`${lines.length} stacks, ${(profile.timeDeltas.reduce((a, b) => a + b, 0) / 1000).toFixed(1)} ms`)

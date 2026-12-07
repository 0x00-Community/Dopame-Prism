import { createHash } from 'node:crypto'
import { existsSync, mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { builtWorker, WorkerClient } from '../tools/lib/worker.ts'
import { Acdev, ROOT, sleep } from './lib/acdev.ts'
import { DIALOG_OPEN } from './lib/dom.ts'
import { EditorUi } from './lib/ui.ts'

const EXPECTED_OPERATIONS = '7471ead53bc2a292a233542c10230db81266c95a5bd1ad7b47672e3a45c529f6'

type Json = Record<string, unknown>

interface Transaction {
  readonly label: string
  readonly operations: readonly Json[]
}

interface Segment {
  readonly name: string
  readonly width: number
  readonly height: number
  readonly layers: readonly string[]
  readonly commits: readonly Transaction[]
}

const args = process.argv.slice(2)
const session = args.indexOf('--session') >= 0 ? args[args.indexOf('--session') + 1] : undefined
const out = args.includes('--out') ? args[args.indexOf('--out') + 1]! : join(ROOT, 'determinism-out')
if (!session) {
  console.error('usage: bun e2e/determinism.ts --session <acdev dev pid> [--out dir]')
  console.error('Needs a running bun run dev:e2e of this repo; it paints, converts to 16 bits, blurs and saves a PSD, then replays the journal.')
  process.exit(2)
}
mkdirSync(out, { recursive: true })

const acdev = new Acdev(session)
const ui = new EditorUi(acdev)
const sha = (bytes: Uint8Array | string): string => createHash('sha256').update(bytes).digest('hex')

function lastSegment(dataDir: string): Segment | null {
  const dir = join(dataDir, 'journal')
  if (!existsSync(dir)) return null
  const frames = (path: string): Json[] =>
    readFileSync(path, 'utf8')
      .trim()
      .split('\n')
      .filter((l) => l.length > 0)
      .map((l) => JSON.parse(l.replace(/^R1 \d+ [0-9a-f]{8} /, '')) as Json)
  // Journal format 2: the newest layout file (<uuid>.<generation>.jman) names the logs in order.
  const layouts = readdirSync(dir)
    .filter((f) => f.endsWith('.jman'))
    .map((f) => join(dir, f))
    .sort((a, b) => statSync(b).mtimeMs - statSync(a).mtimeMs)
  if (!layouts[0]) return null
  const layout = frames(layouts[0])[0] as { logs?: { name: string }[] } | undefined
  const records = (layout?.logs ?? []).flatMap((l) => frames(join(dir, l.name))).filter((r) => r.kind !== 'header')
  const start = records.findLastIndex((r) => r.kind === 'create')
  if (start < 0) return null
  const snap = records[start]!.snapshot as { name: string; width: number; height: number; nodes: { id: string }[] }
  const commits = records.slice(start + 1).filter((r) => r.kind === 'commit').map((r) => r.transaction as Transaction)
  return { name: snap.name, width: snap.width, height: snap.height, layers: snap.nodes.map((n) => n.id), commits }
}

function operationsDigest(segment: Segment): string {
  const commits = segment.commits.map((t) => ({ label: t.label, operations: t.operations.map(({ target_id: _, ...op }) => op) }))
  return sha(JSON.stringify({ width: segment.width, height: segment.height, commits }))
}

async function replay(segment: Segment, threads: number | null): Promise<Uint8Array> {
  const binary = builtWorker()
  if (!binary) throw new Error('no built worker; run tools/build-native.sh')
  const worker = new WorkerClient(binary, { tempPrefix: 'editor-determinism-', sessionId: 'determinism', ...(threads ? { args: ['--threads', String(threads)] } : {}) })
  try {
    const created = await worker.call('document.create', { name: segment.name, width: segment.width, height: segment.height, background: 'white' })
    const id = created.result.document_id as string
    const nodes = created.result.nodes as { id: string }[]
    const layer = new Map(segment.layers.map((from, i) => [from, nodes[i]?.id ?? from]))
    for (const tx of segment.commits) {
      const operations = tx.operations.map((op) => ({ ...op, target_id: layer.get(op.target_id as string) ?? op.target_id }))
      await worker.call('edit.commit', { document_id: id, transaction: { ...tx, document_id: id, operations } })
    }
    const ref = (await worker.call('document.export', { document_id: id, format: 'psd' })).result as { asset_id: string; size: number }
    const parts: Uint8Array[] = []
    for (let offset = 0; offset < ref.size; offset += 8 << 20) {
      parts.push((await worker.call('asset.read', { asset_id: ref.asset_id, offset, length: Math.min(8 << 20, ref.size - offset) })).bin)
    }
    return Buffer.concat(parts)
  } finally {
    worker.close()
  }
}

async function paint(psd: string): Promise<void> {
  await ui.settle()
  const before = ui.tabs()
  acdev.press('n', 'Meta')
  await ui.until('the New dialog', 10_000, () => acdev.page<boolean>(DIALOG_OPEN))
  await sleep(500)
  await ui.enter()
  await ui.until('the new document', 20_000, () => ui.tabs() > before)
  await sleep(1500)
  await ui.tool('Brush Tool', 'B')
  const [x, y, w, h] = ui.view()
  const points: [number, number][] = []
  for (let i = 0; i <= 40; i++) points.push([Math.round(x + w * (0.2 + i * 0.015)), Math.round(y + h * (0.4 + Math.sin(i / 6) * 0.1))])
  acdev.drag(points)
  await sleep(2500)
  await ui.menu('Image', 'Mode', '16 Bits/Channel')
  await ui.until('the 16-bit document', 30_000, () => ui.title().includes('/16'))
  await ui.menu('Filter', 'Blur', 'Gaussian Blur…')
  await sleep(1500)
  acdev.press('Enter')
  await sleep(3000)
  acdev.choose('save', psd)
  await ui.menu('File', 'Save As…')
  await sleep(1500)
  if (acdev.modal()) acdev.press('Enter')
  await ui.until('the saved PSD', 60_000, () => existsSync(psd) && statSync(psd).size > 0)
  await sleep(1000)
}

const screen = acdev.requireScreen()
const psd = join(out, 'saved16.psd')
await paint(psd)
const dataDir = acdev.page<string>(`(async () => (await (await fetch('/health')).json()).worker.dataDir)()`)
const segment = await ui.until('the three commits in the journal', 30_000, () => {
  const s = lastSegment(dataDir)
  return s && s.commits.length >= 3 ? s : null
})
const saved = readFileSync(psd)
const operations = operationsDigest(segment)
const replays: { threads: number | null; psd: string; same: boolean }[] = []
for (const threads of [1, 3, null]) {
  const bytes = await replay(segment, threads)
  replays.push({ threads, psd: sha(bytes), same: Buffer.compare(Buffer.from(bytes), saved) === 0 })
}
const failures = [
  ...(operations === EXPECTED_OPERATIONS ? [] : [`the stroke, mode and blur operations differ from the recorded ones (${operations})`]),
  ...replays.filter((r) => !r.same).map((r) => `the worker replay at ${r.threads ?? 'default'} threads writes other PSD bytes than the session`),
]
const result = { screen, labels: segment.commits.map((t) => t.label), operations, expected: EXPECTED_OPERATIONS, psd: sha(saved), replays, failures }
writeFileSync(join(out, 'determinism.json'), JSON.stringify(result, null, 2))
console.log(JSON.stringify(result, null, 2))
console.log(failures.length ? `FAILED: ${failures.join('; ')}` : `ok: same operations and the same PSD bytes at 1, 3 and default threads, ${out}`)
process.exit(failures.length ? 1 : 0)

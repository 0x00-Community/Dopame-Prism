import { createHash } from 'node:crypto'
import { existsSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { EFFECTS } from '../apps/editor-ui/src/model/filterGallery.ts'
import { filterArgs } from '../apps/editor-ui/src/model/filterArgs.ts'
import type { FilterPreview } from '../apps/editor-ui/src/model/types.ts'
import { Doc } from '../e2e/lib/parityDoc.ts'
import { builtWorker, ROOT, WorkerClient } from './lib/worker.ts'

const DEFAULT_BASELINE = join(ROOT, 'native', 'bench', 'gallery_sweep.json')
const WIDTH = 256
const HEIGHT = 192
const FOREGROUND: [number, number, number] = [200, 40, 60]
const BACKGROUND: [number, number, number] = [240, 228, 200]

interface Case {
  readonly name: string
  readonly filter: FilterPreview
}

interface Digest {
  readonly args: string
  readonly pixels: string
}

interface Baseline {
  readonly schema: 1
  readonly platform: string
  readonly worker: string
  readonly fixture: string
  readonly cases: Readonly<Record<string, Digest>>
}

function usage(): never {
  console.error('usage: bun tools/gallery-sweep.ts [--update | --check] [--baseline file] [--worker path]')
  console.error('Applies every Filter Gallery effect with several slider settings to a fixed fixture in the built worker')
  console.error('and prints the SHA-256 of the filter.apply arguments and of the composite per case.')
  console.error('--update writes the digests to the baseline (default native/bench/gallery_sweep.json); --check compares with it.')
  process.exit(2)
}

function option(args: string[], name: string): string | null {
  const at = args.indexOf(name)
  if (at < 0) return null
  const value = args[at + 1]
  if (!value) usage()
  args.splice(at, 2)
  return value
}

const sha = (bytes: Uint8Array | string): string => createHash('sha256').update(bytes).digest('hex').slice(0, 16)

function cases(): Case[] {
  const out: Case[] = []
  for (const e of EFFECTS) {
    const min = e.rows.map((r) => r.min)
    const max = e.rows.map((r) => r.max)
    const mid = e.rows.map((r) => Math.round((r.min + r.max) / 2))
    const mixed = e.rows.map((r, i) => (i === 0 ? r.max : i === 1 ? r.min : Math.round((r.min + r.max) / 2)))
    const keyed = (values: readonly number[]): Record<string, number> => Object.fromEntries(e.rows.map((r, i) => [r.key, values[i]!]))
    const base = { kind: e.id, radius: 1 } as const
    out.push({ name: `${e.id} default`, filter: base })
    out.push({ name: `${e.id} min`, filter: { ...base, art: keyed(min) } })
    out.push({ name: `${e.id} max`, filter: { ...base, art: keyed(max) } })
    out.push({ name: `${e.id} mixed`, filter: { ...base, art: keyed(mixed) } })
    out.push({ name: `${e.id} colors`, filter: { ...base, art: keyed(mid), foreground: FOREGROUND, background: BACKGROUND } })
  }
  return out
}

async function fixture(doc: Doc): Promise<string> {
  const layer = await doc.layer('fixture', [128, 128, 128, 255])
  await doc.gradient(layer, 0, 0, WIDTH, HEIGHT, [20, 60, 160, 255], [250, 210, 90, 255])
  await doc.rect(layer, 24, 20, 70, 50, [230, 40, 40, 255])
  await doc.rect(layer, 150, 30, 60, 90, [15, 15, 20, 255])
  await doc.rect(layer, 40, 110, 90, 50, [245, 245, 240, 255])
  await doc.rect(layer, 180, 140, 50, 30, [40, 170, 70, 255])
  await doc.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x: 90, y: 50, w: 90, h: 80 }, antialias: true, feather: 0 })
  await doc.op('fill.apply', layer, { color: [90, 200, 230, 255] })
  await doc.op('selection.clear', null, {})
  await doc.op('filter.apply', layer, { kind: 'add_noise', amount: 0.08, distribution: 'gaussian', monochromatic: false, seed: 7 })
  return layer
}

async function undo(doc: Doc): Promise<void> {
  const r = await doc.worker.call('edit.undo', { document_id: doc.snap.document_id, expected_revision: doc.snap.revision })
  doc.snap = r.result.snapshot as Doc['snap']
}

async function sweep(binary: string): Promise<{ fixture: string; digests: Map<string, Digest> }> {
  const worker = new WorkerClient(binary, { tempPrefix: 'gallery-sweep-', requestPrefix: 'g', timeoutMs: 120_000 })
  try {
    const doc = await Doc.create(worker, 'gallery sweep', WIDTH, HEIGHT)
    const layer = await fixture(doc)
    const base = sha(await doc.composite())
    const digests = new Map<string, Digest>()
    for (const c of cases()) {
      const args = filterArgs(c.filter)
      await doc.op('filter.apply', layer, args as unknown as Record<string, unknown>)
      digests.set(c.name, { args: sha(JSON.stringify(args)), pixels: sha(await doc.composite()) })
      await undo(doc)
    }
    if (sha(await doc.composite()) !== base) throw new Error('the fixture changed during the sweep (undo did not restore it)')
    return { fixture: base, digests }
  } finally {
    worker.close()
  }
}

const argv = process.argv.slice(2)
const baselinePath = option(argv, '--baseline') ?? DEFAULT_BASELINE
const binary = option(argv, '--worker') ?? builtWorker()
const update = argv.includes('--update')
const check = argv.includes('--check')
if (argv.some((a) => a !== '--update' && a !== '--check') || (update && check)) usage()
if (!binary) {
  console.error('no built worker; run tools/build-native.sh first')
  process.exit(1)
}

const t0 = performance.now()
const { fixture: fixtureDigest, digests } = await sweep(binary)
for (const [name, d] of digests) console.log(`${name.padEnd(28)} args ${d.args}  pixels ${d.pixels}`)
const all = sha([...digests].map(([n, d]) => `${n} ${d.args} ${d.pixels}`).join('\n'))
console.log(`${digests.size} cases on a ${WIDTH}x${HEIGHT} fixture (${fixtureDigest}) in ${((performance.now() - t0) / 1000).toFixed(1)} s; sweep digest ${all}`)
const platform = `${process.platform}-${process.arch}`

if (update) {
  const baseline: Baseline = { schema: 1, platform, worker: binary.replace(ROOT + '/', ''), fixture: fixtureDigest, cases: Object.fromEntries(digests) }
  writeFileSync(baselinePath, JSON.stringify(baseline, null, 2) + '\n')
  console.log(`wrote ${baselinePath}`)
}

if (check) {
  if (!existsSync(baselinePath)) {
    console.error(`no baseline at ${baselinePath}; record one with --update`)
    process.exit(1)
  }
  const baseline = JSON.parse(readFileSync(baselinePath, 'utf8')) as Baseline
  if (baseline.platform !== platform) console.log(`note: baseline recorded on ${baseline.platform}, this is ${platform}; float results may differ`)
  const problems: string[] = []
  if (baseline.fixture !== fixtureDigest) problems.push(`fixture: baseline ${baseline.fixture}, now ${fixtureDigest}`)
  for (const [name, want] of Object.entries(baseline.cases)) {
    const got = digests.get(name)
    if (!got) problems.push(`${name}: missing`)
    else if (got.args !== want.args || got.pixels !== want.pixels) problems.push(`${name}: args ${want.args} → ${got.args}, pixels ${want.pixels} → ${got.pixels}`)
  }
  for (const name of digests.keys()) if (!(name in baseline.cases)) problems.push(`${name}: not in the baseline`)
  if (Object.keys(baseline.cases).length === 0) problems.push('the baseline has no cases')
  for (const p of problems) console.error(p)
  console.log(problems.length === 0 ? `gallery sweep: all ${digests.size} cases match ${baselinePath.replace(ROOT + '/', '')}` : `gallery sweep: ${problems.length} differences`)
  process.exit(problems.length === 0 ? 0 : 1)
}

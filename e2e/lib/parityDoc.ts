import type { WorkerClient as Worker } from '../../tools/lib/worker.ts'

export type Json = Record<string, unknown>
type Rgba = readonly [number, number, number, number]

export interface Node {
  readonly id: string
  readonly kind: string
  readonly parent_id: string | null
  readonly name: string
  readonly blend_mode: string
  readonly opacity: number
  readonly fill?: number
  readonly blend_if?: Json
  readonly clipped?: boolean
  readonly mask?: Json
  readonly vector_mask?: Json
  readonly style?: Json
  readonly adjustment?: { readonly kind: string }
  readonly artboard?: { readonly background: string }
}

export interface Snapshot {
  readonly document_id: string
  readonly revision: number
  readonly width: number
  readonly height: number
  readonly bit_depth?: number
  readonly nodes: readonly Node[]
}

function storedIn8Bits(op: Json): Json {
  const args = op.args as Json
  if (op.op === 'layer.opacity.set') return { ...op, args: { opacity: Math.round((args.opacity as number) * 255) / 255 } }
  if (op.op === 'layer.fill.set') return { ...op, args: { fill: Math.round((args.fill as number) * 255) / 255 } }
  return op
}

export class Doc {
  snap: Snapshot

  constructor(
    readonly worker: Worker,
    snap: Snapshot,
  ) {
    this.snap = snap
  }

  static async create(worker: Worker, name: string, width: number, height: number): Promise<Doc> {
    const r = await worker.call('document.create', { name, width, height, background: 'white' })
    return new Doc(worker, r.result as unknown as Snapshot)
  }

  get bg(): string {
    return this.snap.nodes[0]!.id
  }

  async commit(ops: readonly Json[]): Promise<void> {
    ops = ops.map(storedIn8Bits)
    const tx = {
      transaction_id: `tx${this.snap.revision}`,
      expected_revision: this.snap.revision,
      origin: 'human',
      label: 'parity case',
      policy: { principal: 'user', scopes: ['document:write'], approved: true },
      operations: ops,
    }
    const r = await this.worker.call('edit.commit', { document_id: this.snap.document_id, transaction: tx })
    this.snap = r.result.snapshot as Snapshot
  }

  async op(op: string, target: string | null, args: Json): Promise<void> {
    await this.commit([{ op, ...(target ? { target_id: target } : {}), args }])
  }

  async added(op: string, target: string | null, args: Json): Promise<string> {
    const before = new Set(this.snap.nodes.map((n) => n.id))
    await this.op(op, target, args)
    const fresh = this.snap.nodes.filter((n) => !before.has(n.id))
    const id = fresh[fresh.length - 1]?.id
    if (!id) throw new Error(`${op} created no node`)
    return id
  }

  layer(name: string, fill?: Rgba): Promise<string> {
    return this.added('layer.create', null, { name, ...(fill ? { fill } : {}) })
  }

  gradient(layer: string, x0: number, y0: number, x1: number, y1: number, from: Rgba, to: Rgba): Promise<void> {
    return this.op('gradient.apply', layer, { kind: 'linear', x0, y0, x1, y1, from, to, opacity: 1 })
  }

  rect(layer: string, x: number, y: number, w: number, h: number, color: Rgba): Promise<void> {
    return this.op('fill.apply', layer, { color, rect: { x, y, w, h } })
  }

  async ellipseMask(layer: string, x: number, y: number, w: number, h: number, feather: number): Promise<void> {
    await this.op('selection.set', null, { mode: 'replace', shape: { kind: 'ellipse', x, y, w, h }, antialias: true, feather })
    await this.op('mask.add', layer, { from: 'selection' })
    await this.op('selection.clear', null, {})
  }

  async exportPsd(): Promise<Uint8Array> {
    const r = await this.worker.call('document.export', { document_id: this.snap.document_id, format: 'psd' })
    const size = r.result.size as number
    const out = new Uint8Array(size)
    for (let at = 0; at < size; at += 8 << 20) {
      const part = await this.worker.call('asset.read', { asset_id: r.result.asset_id, offset: at, length: 8 << 20 })
      out.set(part.bin, at)
    }
    await this.worker.call('asset.release', { asset_id: r.result.asset_id })
    return out
  }

  async composite(): Promise<Uint8Array> {
    const r = await this.worker.call('composite.read', { document_id: this.snap.document_id, rect: { x: 0, y: 0, w: this.snap.width, h: this.snap.height } })
    return r.bin
  }
}

export async function openPsd(worker: Worker, file: Uint8Array, name: string): Promise<Doc> {
  const begun = await worker.call('asset.begin', { name, size: file.length })
  const chunk = begun.result.chunk_bytes as number
  for (let at = 0; at < file.length; at += chunk) {
    await worker.call('asset.chunk', { asset_id: begun.result.asset_id, offset: at }, file.subarray(at, Math.min(file.length, at + chunk)))
  }
  await worker.call('asset.commit', { asset_id: begun.result.asset_id })
  const r = await worker.call('document.open', { asset_id: begun.result.asset_id })
  await worker.call('asset.release', { asset_id: begun.result.asset_id })
  return new Doc(worker, r.result as unknown as Snapshot)
}

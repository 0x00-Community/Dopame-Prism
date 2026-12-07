import type { DisplaySpace } from '../model/colorProfile.ts'
import type { WrittenFormat } from '../model/exportOutcome.ts'
import { ownsPixels } from '../model/layerTree.ts'
import { type CmykProof, LUT_SIZE, lutFromWire, type ProofLut } from '../model/proofLut.ts'
import type { CompatReport, ExportFormat, Rect, Snapshot } from '../model/types.ts'
import type { AssetRef } from './assets.ts'
import { call, newId } from '../platform/rpc.ts'

// A create, open or duplicate whose commit was on disk but whose reply could not be built in full answers with the
// receipt fields only (`degraded`); the document is there, so its snapshot is read.
export async function wholeSnapshot<T extends Snapshot>(result: T): Promise<T> {
  if (Array.isArray(result.nodes)) return result
  const snapshot = (await call<Snapshot>('document.snapshot', { document_id: result.document_id })).result
  return { ...result, ...snapshot }
}

export interface ReadHost {
  readonly id: string
  readonly snapshot: Snapshot
}

export interface ExportOptions {
  readonly width?: number
  readonly height?: number
  readonly matte?: readonly [number, number, number]
  readonly convert_srgb?: boolean
  readonly embed_profile?: boolean
  readonly layer?: string
  readonly trim?: boolean
  readonly colors?: number
  readonly dither?: boolean
  readonly scale?: number
  readonly tga_bits?: 16 | 24 | 32
  readonly rle?: boolean
  readonly ascii?: boolean
  readonly raw_header?: number
  readonly interleaved?: boolean
  readonly byte_order?: 'mac' | 'ibm'
  readonly alpha_channels?: boolean
}

export type ExportResult = AssetRef & {
  export_report?: CompatReport
  written?: WrittenFormat
  empty?: boolean
  x?: number
  y?: number
  width?: number
  height?: number
}

export async function layersAt(doc: ReadHost, x: number, y: number): Promise<string[]> {
  if (x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return []
  const ids = doc.snapshot.nodes.filter((n) => n.visible && ownsPixels(n)).map((n) => n.id)
  const hits = await Promise.all(
    ids.map(async (id) => {
      const r = await call<{ rect: Rect }>('layer.read', { document_id: doc.id, layer_id: id, rect: { x, y, w: 1, h: 1 } })
      return (r.bin[3] ?? 0) > 0 ? id : null
    }),
  )
  return hits.filter((id): id is string => id !== null).reverse()
}

export async function proofLut(doc: ReadHost, proof: CmykProof, display: DisplaySpace): Promise<{ lut: ProofLut; buildMs: number; name: string }> {
  const reply = await call<{ size: number; out_of_gamut: number; build_ms: number; name: string }>('proof.lut', {
    document_id: doc.id,
    profile: proof.profile,
    intent: proof.intent,
    bpc: proof.bpc,
    simulate: proof.simulate,
    display,
    size: LUT_SIZE,
  })
  const r = reply.result
  return { lut: lutFromWire(reply.bin, r.size, r.out_of_gamut), buildMs: r.build_ms, name: r.name }
}

export async function sampleArea(doc: ReadHost, x: number, y: number, size: number, layer: string | null): Promise<[number, number, number]> {
  const r = Math.floor(size / 2)
  const x0 = Math.max(0, x - r)
  const y0 = Math.max(0, y - r)
  const rect = { x: x0, y: y0, w: Math.min(doc.snapshot.width, x + r + 1) - x0, h: Math.min(doc.snapshot.height, y + r + 1) - y0 }
  const reply = layer
    ? await call<{ rect: Rect }>('layer.read', { document_id: doc.id, layer_id: layer, rect })
    : await call<{ rect: Rect }>('composite.read', { document_id: doc.id, rect })
  const px = reply.bin
  let a = 0
  const sum = [0, 0, 0]
  for (let i = 0; i < px.length; i += 4) {
    const w = px[i + 3]!
    a += w
    for (let c = 0; c < 3; c++) sum[c]! += px[i + c]! * w
  }
  if (a === 0) return [0, 0, 0]
  return [Math.round(sum[0]! / a), Math.round(sum[1]! / a), Math.round(sum[2]! / a)]
}

export async function exportAsset(doc: ReadHost, format: ExportFormat, quality: number, options: ExportOptions): Promise<ExportResult> {
  const payload = { document_id: doc.id, format, quality, convert_srgb: format !== 'psd', ...options }
  const reply = await call<ExportResult>('document.export', payload, { idempotencyKey: newId('export') })
  return reply.result
}

import type { DisplayBackend } from '../model/display.ts'
import { isAdjustment, isGroup } from '../model/layerTree.ts'
import type { Rect, Snapshot } from '../model/types.ts'
import { GoldenDiff } from '../platform/golden.ts'
import { call } from '../platform/rpc.ts'

const CHUNK = 1024

export interface VerifyHost {
  readonly id: string
  readonly snapshot: Snapshot
  readonly display: DisplayBackend
}

export async function verifyMask(host: VerifyHost, layer: string, regions: ReadonlyArray<{ rect: Rect; bytes: Uint8Array | null }>): Promise<void> {
  const diff = new GoldenDiff()
  for (const { rect, bytes } of regions) if (bytes) diff.add(bytes, await host.display.readMask(layer, rect), rect, 1)
  diff.report({ layer, channel: 'mask' })
}

export async function verifyLayer(host: VerifyHost, layer: string, regions: ReadonlyArray<{ rect: Rect; rgba: Uint8Array }>): Promise<void> {
  const diff = new GoldenDiff()
  for (const { rect, rgba } of regions) diff.add(rgba, await host.display.readPixels({ layer }, rect), rect)
  diff.report({ layer })
}

export async function verifyComposite(host: VerifyHost): Promise<number> {
  const diff = new GoldenDiff()
  const { width, height } = host.snapshot
  for (let y = 0; y < height; y += CHUNK) {
    for (let x = 0; x < width; x += CHUNK) {
      const rect = { x, y, w: Math.min(CHUNK, width - x), h: Math.min(CHUNK, height - y) }
      const reply = await call<{ rect: Rect }>('composite.read', { document_id: host.id, rect, level: 0 })
      diff.add(reply.bin, await host.display.readPixels('composite', rect), rect)
    }
  }
  diff.report({ composite: host.display.kind, groups: String(host.snapshot.nodes.filter(isGroup).length), adjustments: String(host.snapshot.nodes.filter(isAdjustment).length) })
  return diff.maxDiff
}

export async function verifyPreview(host: VerifyHost, layer: string, label: string, preview: { rect: Rect; rgba: Uint8Array }): Promise<void> {
  const reply = await call<{ rect: Rect }>('layer.read', { document_id: host.id, layer_id: layer, rect: preview.rect, level: 0 })
  const got = reply.result.rect
  if (got.x !== preview.rect.x || got.y !== preview.rect.y || got.w !== preview.rect.w || got.h !== preview.rect.h) return
  const diff = new GoldenDiff()
  diff.add(reply.bin, preview.rgba, got)
  diff.report({ layer, preview: label })
}

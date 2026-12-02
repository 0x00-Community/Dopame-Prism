import { ADJUST_LABELS, adjustArgs } from '../../model/adjustments.ts'
import { isGroup } from '../../model/layerTree.ts'
import { store } from '../../state/store.ts'
import { recordStep } from '../../state/presets/macroStore.ts'
import { op } from '../../model/ops.ts'
import type { Adjustment } from '../../model/types.ts'
import type { DocumentSession } from '../../session/session.ts'
import { commitLocal, guarded, channelArg } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'

export function previewAdjust(adj: Adjustment | null): void {
  const doc = store.doc
  if (!doc) return
  doc.display.setAdjust(adj && !doc.maskTarget && !doc.channelTarget ? doc.activeLayerId : null, adj)
  viewport.invalidate()
}

export function applyAdjust(adj: Adjustment, doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  doc.display.setAdjust(null, null)
  const layer = guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', locks: { verb: 'complete the command', refuse: ['pixels'] } })
  if (!layer) {
    viewport.invalidate()
    return
  }
  recordStep(ADJUST_LABELS[adj.kind], { kind: 'adjust', adj })
  if (doc.maskTarget || doc.channelTarget) {
    void guarded(() => doc.commit(ADJUST_LABELS[adj.kind], [op('adjust.apply', layer.id, { ...adjustArgs(adj), ...channelArg(doc) })])).then(() =>
      viewport.invalidate(),
    )
    return
  }
  if (layer.bounds.w > 0 && layer.bounds.h > 0) doc.display.bakeAdjust(layer.id, layer.bounds, adj)
  viewport.invalidate()
  void commitLocal(doc, ADJUST_LABELS[adj.kind], [op('adjust.apply', layer.id, adjustArgs(adj))], layer.id).finally(() => viewport.invalidate())
}

export function autoAdjust(mode: 'tone' | 'contrast' | 'color' | 'equalize', doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const layer = guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', mask: 'This command works on layer pixels only.', locks: { verb: 'complete the command', refuse: ['pixels'] } })
  if (!layer) return
  const labels = { tone: 'Auto Tone', contrast: 'Auto Contrast', color: 'Auto Color', equalize: 'Equalize' } as const
  recordStep(labels[mode], { kind: 'autoAdjust', mode })
  void guarded(() => doc.commit(labels[mode], [op('adjust.auto', layer.id, { mode })])).finally(() => viewport.invalidate())
}

export interface ChannelBins {
  readonly l: Uint32Array
  readonly r: Uint32Array
  readonly g: Uint32Array
  readonly b: Uint32Array
}

export async function layerHistogram(): Promise<ChannelBins | null> {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer || isGroup(layer) || layer.bounds.w <= 0 || layer.bounds.h <= 0) return null
  const px = await doc.display.readPixels({ layer: layer.id }, layer.bounds)
  const bins = { l: new Uint32Array(256), r: new Uint32Array(256), g: new Uint32Array(256), b: new Uint32Array(256) }
  for (let i = 0; i < px.length; i += 4) {
    if (px[i + 3] === 0) continue
    bins.l[Math.round(0.299 * px[i]! + 0.587 * px[i + 1]! + 0.114 * px[i + 2]!)]!++
    bins.r[px[i]!]!++
    bins.g[px[i + 1]!]!++
    bins.b[px[i + 2]!]!++
  }
  return bins
}

export async function compositeHistogram(): Promise<ChannelBins | null> {
  const doc = store.doc
  if (!doc) return null
  const h = await doc.histogram()
  return { l: Uint32Array.from(h.l), r: Uint32Array.from(h.r), g: Uint32Array.from(h.g), b: Uint32Array.from(h.b) }
}

export type AdjustPick = 'black' | 'gray' | 'white'
type PickHandler = (mode: AdjustPick, rgb: readonly [number, number, number]) => void

let pickHandler: PickHandler | null = null

export function armAdjustPick(mode: AdjustPick | null, onPick?: PickHandler): void {
  pickHandler = mode && onPick ? onPick : null
  if (store.state.adjustPick !== (pickHandler ? mode : null)) store.set({ adjustPick: pickHandler ? mode : null })
}

export function adjustPickAt(x: number, y: number): void {
  const doc = store.doc
  const mode = store.state.adjustPick
  const handler = pickHandler
  if (!doc || !mode || !handler || x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return
  void doc.sampleComposite(Math.floor(x), Math.floor(y)).then((px) => handler(mode, [px[0]!, px[1]!, px[2]!]))
}

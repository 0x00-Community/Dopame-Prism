import { ADJUST_LABELS, adjustArgs } from '../adjustments.ts'
import { isGroup } from '../layerTree.ts'
import { store } from '../store.ts'
import { recordStep } from '../macroStore.ts'
import { op } from '../ops.ts'
import type { Adjustment } from '../types.ts'
import { viewport, commitLocal, guarded, channelArg } from './internal.ts'
import { guardLayer } from './guard.ts'

export function previewAdjust(adj: Adjustment | null): void {
  const doc = store.doc
  if (!doc) return
  doc.display.setAdjust(adj && !doc.maskTarget && !doc.channelTarget ? doc.activeLayerId : null, adj)
  viewport.invalidate()
}

export function applyAdjust(adj: Adjustment): void {
  const doc = store.doc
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

// Image > Auto Tone / Auto Contrast / Auto Color and Adjustments > Equalize: computed by
// the worker from the layer's histogram (protocol §5.7), applied at once as in Photoshop.
export function autoAdjust(mode: 'tone' | 'contrast' | 'color' | 'equalize'): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', mask: 'This command works on layer pixels only.', locks: { verb: 'complete the command', refuse: ['pixels'] } })
  if (!layer) return
  const labels = { tone: 'Auto Tone', contrast: 'Auto Contrast', color: 'Auto Color', equalize: 'Equalize' } as const
  recordStep(labels[mode], { kind: 'autoAdjust', mode })
  void guarded(() => doc.commit(labels[mode], [op('adjust.auto', layer.id, { mode })])).finally(() => viewport.invalidate())
}

export async function layerHistogram(): Promise<Uint32Array | null> {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer || isGroup(layer) || layer.bounds.w <= 0 || layer.bounds.h <= 0) return null
  const px = await doc.display.readPixels({ layer: layer.id }, layer.bounds)
  const bins = new Uint32Array(256)
  for (let i = 0; i < px.length; i += 4) {
    if (px[i + 3] === 0) continue
    bins[Math.round(0.299 * px[i]! + 0.587 * px[i + 1]! + 0.114 * px[i + 2]!)]!++
  }
  return bins
}

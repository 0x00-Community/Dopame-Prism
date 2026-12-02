import { ownsPixels } from '../../model/layerTree.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import { isIdentity, warpPreset, type WarpStyle } from '../../model/geometry/warp.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'
import { notify } from '../../state/notify.ts'

export function beginWarp(): void {
  const doc = store.doc
  if (!doc) return
  if (store.state.transform) store.set({ transform: null })
  const layer = guardLayer(doc, {
    group: 'warp it',
    hidden: 'warp it',
    text: 'warping',
    mask: 'Warp on layer masks is not supported yet.',
    locks: { verb: 'warp it', refuse: ['pixels', 'position'] },
  })
  if (!layer) return
  if (!ownsPixels(layer)) {
    notify('refusal', 'Could not warp it because the target layer is an adjustment layer.')
    return
  }
  if (doc.selection) {
    notify('refusal', 'Warp transforms whole layers; deselect first.')
    return
  }
  if (layer.bounds.w <= 0 || layer.bounds.h <= 0) {
    notify('refusal', 'Could not use Warp because the layer is empty.')
    return
  }
  const box = { ...layer.bounds }
  store.set({ warp: { layerId: layer.id, box, points: warpPreset(box, 'custom', 0), style: 'custom', bend: 50 }, menu: null })
  preview(doc)
}

export function updateWarp(points: readonly number[]): void {
  const doc = store.doc
  const warp = store.state.warp
  if (!doc || !warp) return
  store.set({ warp: { ...warp, points, style: 'custom' } })
  preview(doc)
}

export function setWarpStyle(style: WarpStyle, bend: number): void {
  const doc = store.doc
  const warp = store.state.warp
  if (!doc || !warp) return
  store.set({ warp: { ...warp, style, bend, points: warpPreset(warp.box, style, style === 'custom' ? 0 : bend) } })
  preview(doc)
}

function preview(doc: DocumentSession): void {
  const warp = store.state.warp
  if (!warp) return
  const filter = { kind: 'warp' as const, radius: 1, points: [...warp.points], box: warp.box, canvas: { w: doc.snapshot.width, h: doc.snapshot.height } }
  doc.display.setFilter(isIdentity(warp.points, warp.box) ? null : warp.layerId, isIdentity(warp.points, warp.box) ? null : filter)
  viewport.invalidate()
}

function clear(doc: DocumentSession): void {
  doc.display.setFilter(null, null)
  viewport.invalidate()
}

export function cancelWarp(): void {
  const doc = store.doc
  store.set({ warp: null })
  if (doc) clear(doc)
}

export function commitWarp(): void {
  const doc = store.doc
  const warp = store.state.warp
  if (!doc || !warp) return
  store.set({ warp: null })
  if (isIdentity(warp.points, warp.box)) return clear(doc)
  const verify = store.state.hud ? doc.display.readFilterPreview() : Promise.resolve(null)
  void guarded(async () => {
    const shown = await verify
    await doc.commit('Warp', [op('layer.warp', warp.layerId, { points: [...warp.points], box: warp.box })], { onApply: () => clear(doc) })
    if (shown) await doc.verifyPreview(warp.layerId, 'Warp', shown)
  }).finally(() => clear(doc))
}

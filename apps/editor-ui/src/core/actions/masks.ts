import { store } from '../store.ts'
import { op } from '../ops.ts'
import { viewport, guarded } from './internal.ts'
import { guardLayer } from './guard.ts'

export type MaskSource = 'reveal_all' | 'hide_all' | 'selection' | 'selection_inverse'

export function addMask(from?: MaskSource): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, { locks: { verb: 'add a layer mask', refuse: [] } })
  if (!layer) return
  if (layer.mask) {
    store.set({ status: 'The layer already has a layer mask.' })
    return
  }
  const source = from ?? (doc.selection ? 'selection' : 'reveal_all')
  void guarded(() => doc.commit('Add Layer Mask', [op('mask.add', layer.id, { from: source })])).then(() => {
    doc.setActive(layer.id, true)
    viewport.invalidate()
  })
}

export function deleteMask(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !id || !doc.layers.find((n) => n.id === id)?.mask) return
  void guarded(() => doc.commit('Delete Layer Mask', [op('mask.delete', id, {})])).then(() => viewport.invalidate())
}

export function applyMask(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !id || !doc.layers.find((n) => n.id === id)?.mask) return
  void guarded(() => doc.commit('Apply Layer Mask', [op('mask.apply', id, {})])).then(() => viewport.invalidate())
}

export function enableMask(id: string, enabled: boolean): void {
  const doc = store.doc
  if (!doc || !doc.layers.find((n) => n.id === id)?.mask) return
  void guarded(() => doc.commit(enabled ? 'Enable Layer Mask' : 'Disable Layer Mask', [op('mask.enable', id, { enabled })])).then(() =>
    viewport.invalidate(),
  )
}

export function selectionFromMask(id: string, mode: 'replace' | 'add' | 'subtract' | 'intersect' = 'replace'): void {
  const doc = store.doc
  if (!doc || !doc.layers.find((n) => n.id === id)?.mask) return
  const labels = { replace: 'Load Selection', add: 'Add to Selection', subtract: 'Subtract from Selection', intersect: 'Intersect Selection' }
  void guarded(() => doc.commit(labels[mode], [op('selection.from_mask', id, { mode })])).then(() => viewport.invalidate())
}

export function invertMask(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !id || !doc.layers.find((n) => n.id === id)?.mask) return
  void guarded(() => doc.commit('Invert', [op('adjust.apply', id, { kind: 'invert', channel: 'mask' })])).then(() => viewport.invalidate())
}

let maskPreview: string | null = null

export function previewMaskProperties(id: string, props: { density?: number; feather?: number }): void {
  const doc = store.doc
  if (!doc) return
  const first = maskPreview !== id
  maskPreview = id
  void guarded(() => doc.commit('Mask Properties', [op('mask.properties', id, props)], { amend: !first })).then(() => viewport.invalidate())
}

export function commitMaskProperties(id: string, props: { density?: number; feather?: number }): void {
  const doc = store.doc
  if (!doc) return
  const amend = maskPreview === id
  maskPreview = null
  void guarded(() => doc.commit('Mask Properties', [op('mask.properties', id, props)], { amend })).then(() => viewport.invalidate())
}

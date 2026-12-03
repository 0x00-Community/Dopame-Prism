import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import { guarded } from '../core/internal.ts'
import { docState } from '../core/docState.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'
import { notify } from '../../state/notify.ts'

export type MaskSource = 'reveal_all' | 'hide_all' | 'selection' | 'selection_inverse'

export function addMask(from?: MaskSource): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, { locks: { verb: 'add a layer mask', refuse: [] } })
  if (!layer) return
  if (layer.mask) {
    notify('refusal', 'The layer already has a layer mask.')
    return
  }
  const source = from ?? (doc.selection ? 'selection' : 'reveal_all')
  void guarded(() => doc.commit('Add Layer Mask', [op('mask.add', layer.id, { from: source })])).then(() => {
    doc.setActive(layer.id, true)
    if (store.state.activePath?.startsWith('vm:')) store.set({ activePath: null, penSubpath: null, pathAnchor: null })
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

const amending = docState(() => ({ mask: null as string | null, vector: null as string | null }))

export function previewMaskProperties(id: string, props: { density?: number; feather?: number }): void {
  const doc = store.doc
  if (!doc) return
  const state = amending(doc)
  const first = state.mask !== id
  state.mask = id
  void guarded(() => doc.commit('Mask Properties', [op('mask.properties', id, props)], { amend: !first })).then(() => viewport.invalidate())
}

export function commitMaskProperties(id: string, props: { density?: number; feather?: number }): void {
  const doc = store.doc
  if (!doc) return
  const state = amending(doc)
  const amend = state.mask === id
  state.mask = null
  void guarded(() => doc.commit('Mask Properties', [op('mask.properties', id, props)], { amend })).then(() => viewport.invalidate())
}

export type VectorMaskSource = 'reveal_all' | 'hide_all' | 'path'

export const vectorMaskPathId = (layerId: string): string => `vm:${layerId}`

export const vectorMaskTargeted = (doc: { readonly maskTarget: boolean; readonly activeLayerId: string }, activePath: string | null): boolean =>
  !doc.maskTarget && activePath === vectorMaskPathId(doc.activeLayerId)

export function addVectorMask(from: VectorMaskSource): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, { locks: { verb: 'add a vector mask', refuse: [] } })
  if (!layer) return
  if (layer.vector_mask) {
    notify('refusal', 'The layer already has a vector mask.')
    return
  }
  const path = from === 'path' ? doc.snapshot.paths?.find((p) => p.id === store.state.activePath && !p.vector_mask) : undefined
  if (from === 'path' && !path) {
    notify('refusal', 'Select a path in the Paths panel first.')
    return
  }
  const args = path ? { from, path_id: path.id } : { from }
  void guarded(() => doc.commit('Add Vector Mask', [op('vector_mask.add', layer.id, args)])).then(() => {
    store.set({ activePath: vectorMaskPathId(layer.id), penSubpath: null, pathAnchor: null })
    viewport.invalidate()
  })
}

const vectorLayer = (id: string | undefined) => (id ? store.doc?.layers.find((n) => n.id === id && n.vector_mask) : undefined)

export function deleteVectorMask(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !vectorLayer(id)) return
  void guarded(() => doc.commit('Delete Vector Mask', [op('vector_mask.delete', id!, {})])).then(() => {
    if (store.state.activePath === vectorMaskPathId(id!)) store.set({ activePath: null, penSubpath: null, pathAnchor: null })
    viewport.invalidate()
  })
}

export function enableVectorMask(id: string, enabled: boolean): void {
  const doc = store.doc
  if (!doc || !vectorLayer(id)) return
  void guarded(() => doc.commit(enabled ? 'Enable Vector Mask' : 'Disable Vector Mask', [op('vector_mask.enable', id, { enabled })])).then(() =>
    viewport.invalidate(),
  )
}

export function rasterizeVectorMask(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !vectorLayer(id)) return
  void guarded(() => doc.commit('Rasterize Vector Mask', [op('vector_mask.rasterize', id!, {})])).then(() => {
    if (store.state.activePath === vectorMaskPathId(id!)) store.set({ activePath: null, penSubpath: null, pathAnchor: null })
    viewport.invalidate()
  })
}

export function previewVectorMaskProperties(id: string, props: { density?: number; feather?: number }): void {
  const doc = store.doc
  if (!doc) return
  const state = amending(doc)
  const first = state.vector !== id
  state.vector = id
  void guarded(() => doc.commit('Vector Mask Properties', [op('vector_mask.properties', id, props)], { amend: !first })).then(() =>
    viewport.invalidate(),
  )
}

export function commitVectorMaskProperties(id: string, props: { density?: number; feather?: number }): void {
  const doc = store.doc
  if (!doc) return
  const state = amending(doc)
  const amend = state.vector === id
  state.vector = null
  void guarded(() => doc.commit('Vector Mask Properties', [op('vector_mask.properties', id, props)], { amend })).then(() => viewport.invalidate())
}

export function selectVectorMask(id: string): void {
  const doc = store.doc
  if (!doc || !vectorLayer(id)) return
  doc.setActive(id, false)
  store.set({ activePath: vectorMaskPathId(id), penSubpath: null, pathAnchor: null })
}

export function linkMask(id: string, part: 'mask' | 'vector_mask', linked: boolean): void {
  const doc = store.doc
  const layer = doc?.layers.find((n) => n.id === id)
  if (!doc || !layer || (part === 'mask' ? !layer.mask : !layer.vector_mask)) return
  const label = `${linked ? 'Link' : 'Unlink'} ${part === 'mask' ? 'Layer Mask' : 'Vector Mask'}`
  void guarded(() => doc.commit(label, [op(part === 'mask' ? 'mask.link' : 'vector_mask.link', id, { linked })])).then(() => viewport.invalidate())
}

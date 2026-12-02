import { op } from '../../model/ops.ts'
import { store } from '../../state/store.ts'
import type { LayerNode } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'

function empty(n: LayerNode): boolean {
  const c = n.content_bounds ?? n.bounds
  return n.kind === 'raster' && c.w <= 0 && c.h <= 0 && !n.mask && !n.style
}

export function deleteEmptyLayers(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const gone = doc.layers.filter(empty)
    if (gone.length === 0) {
      store.set({ status: 'Delete All Empty Layers: no empty layers.' })
      return
    }
    await doc.commit('Delete All Empty Layers', gone.map((n) => op('layer.delete', n.id, {})))
    store.set({ status: `Deleted ${gone.length} empty layer${gone.length === 1 ? '' : 's'}` })
  }) as Promise<void>
}

export function flattenAllMasks(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const masked = doc.layers.filter((n) => n.mask && n.kind === 'raster')
    if (masked.length === 0) {
      store.set({ status: 'Flatten All Masks: no pixel layer has a layer mask.' })
      return
    }
    await doc.commit('Flatten All Masks', masked.map((n) => op('mask.apply', n.id, {})))
    store.set({ status: `Applied ${masked.length} layer mask${masked.length === 1 ? '' : 's'}` })
  }) as Promise<void>
}

export function flattenAllLayerEffects(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const styled = doc.layers.filter((n) => n.style && !n.effects_hidden && n.kind !== 'group').map((n) => n.id)
    if (styled.length === 0) {
      store.set({ status: 'Flatten All Layer Effects: no layer has visible effects.' })
      return
    }
    let first = true
    for (const id of styled) {
      const at = doc.layers.findIndex((n) => n.id === id)
      const node = doc.layers[at]
      if (!node) continue
      const before = new Set(doc.layers.map((n) => n.id))
      await doc.commit('Flatten All Layer Effects', [op('layer.create', '', { name: node.name, index: at + 1 })], first ? {} : { amend: true })
      first = false
      const blank = doc.layers.find((n) => !before.has(n.id))
      if (!blank) continue
      await doc.commit('Flatten All Layer Effects', [op('layer.merge', blank.id, { with: [id], name: node.name })], { amend: true })
    }
    store.set({ status: `Flattened the effects of ${styled.length} layer${styled.length === 1 ? '' : 's'}` })
  }) as Promise<void>
}

import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { BlendMode } from '../../model/types.ts'
import { viewport } from '../../platform/viewport.ts'
import { guarded } from '../core/internal.ts'
import { keptFilter, smartFilterLabel } from '../filters/filters.ts'
import { notify } from '../../state/notify.ts'

export function setSmartFilter(layerId: string, index: number, enabled: boolean): void {
  const doc = store.doc
  if (!doc) return
  const kept = doc.layers.find((n) => n.id === layerId)?.smart?.filters?.[index]
  if (enabled && kept && keptFilter(kept.args)) {
    notify('refusal', `${smartFilterLabel(kept.args)} is a Photoshop smart filter the editor cannot apply; it stays off and is kept in the file.`)
    return
  }
  const label = index < 0 ? (enabled ? 'Enable Smart Filters' : 'Disable Smart Filters') : enabled ? 'Enable Smart Filter' : 'Disable Smart Filter'
  void guarded(() => doc.commit(label, [op('layer.smart.filter.set', layerId, { index, enabled })]))
}

export function deleteSmartFilter(layerId: string, index: number): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit(index < 0 ? 'Clear Smart Filters' : 'Delete Smart Filter', [op('layer.smart.filter.delete', layerId, { index })]))
}

export function openSmartFilterBlending(layerId: string, index: number): void {
  const doc = store.doc
  const f = doc?.layers.find((n) => n.id === layerId)?.smart?.filters?.[index]
  if (!doc || !f) return
  doc.setActive(layerId)
  store.set({ filterBlend: { layerId, index, label: smartFilterLabel(f.args) }, dialog: 'smartFilterBlend' })
}

export function previewSmartFilterBlending(target: { readonly layerId: string; readonly index: number }, blend: BlendMode, opacity: number, first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const args = { index: target.index, blend, opacity: Math.round(opacity * 100) / 100 }
  return guarded(() => doc.commitPreview('Smart Filter Blending Options', [op('layer.smart.filter.set', target.layerId, args)], 'smart-filter-blend', { amend: !first })).then(() =>
    viewport.invalidate(),
  )
}

export function cancelSmartFilterBlending(): Promise<void> {
  const doc = store.doc
  return doc ? guarded(() => doc.dropPreview()) : Promise.resolve()
}

export function addSmartFilterMask(layerId: string, from: 'reveal_all' | 'hide_all' | 'selection' | 'selection_inverse' = 'reveal_all'): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit('Add Filter Mask', [op('layer.smart.mask.add', layerId, { from })]))
}

export function deleteSmartFilterMask(layerId: string): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit('Delete Filter Mask', [op('layer.smart.mask.delete', layerId, {})]))
}

export function setSmartFilterMask(layerId: string, change: { readonly enabled: boolean } | { readonly linked: boolean }): void {
  const doc = store.doc
  if (!doc) return
  const label = 'enabled' in change ? (change.enabled ? 'Enable Filter Mask' : 'Disable Filter Mask') : change.linked ? 'Link Filter Mask' : 'Unlink Filter Mask'
  void guarded(() => doc.commit(label, [op('layer.smart.mask.set', layerId, change)]))
}

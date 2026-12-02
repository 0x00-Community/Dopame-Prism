import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import { guarded } from '../core/internal.ts'

export function setSmartFilter(layerId: string, index: number, enabled: boolean): void {
  const doc = store.doc
  if (!doc) return
  const label = index < 0 ? (enabled ? 'Enable Smart Filters' : 'Disable Smart Filters') : enabled ? 'Enable Smart Filter' : 'Disable Smart Filter'
  void guarded(() => doc.commit(label, [op('layer.smart.filter.set', layerId, { index, enabled })]))
}

export function deleteSmartFilter(layerId: string, index: number): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit(index < 0 ? 'Clear Smart Filters' : 'Delete Smart Filter', [op('layer.smart.filter.delete', layerId, { index })]))
}

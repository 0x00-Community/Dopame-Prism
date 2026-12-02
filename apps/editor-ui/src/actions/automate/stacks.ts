import { op, type OpArgs } from '../../model/ops.ts'
import { store } from '../../state/store.ts'
import { guarded } from '../core/internal.ts'
import { panoramaSeamOps } from './photomerge.ts'
import { notify } from '../../state/notify.ts'

export function autoAlignLayers(ids: readonly string[], mode: 'reposition' | 'sequence'): void {
  const d = store.doc
  if (!d || ids.length < 2) return
  void guarded(() => d.commit('Auto-Align Layers', [op('layers.auto_align', '', { ids: [...ids], ...(mode === 'sequence' ? { chain: true } : {}) })]))
}

export function autoBlendLayers(ids: readonly string[], method: 'panorama' | 'stack'): void {
  const d = store.doc
  if (!d || ids.length < 2) return
  if (method === 'stack') {
    void guarded(() => d.commit('Auto-Blend Layers', [op('layers.auto_blend', '', { ids: [...ids] })]))
    return
  }
  const ops = panoramaSeamOps(d.layers.filter((n) => ids.includes(n.id)))
  if (ops.length === 0) {
    notify('refusal', 'Auto-Blend: the selected layers do not overlap.')
    return
  }
  void guarded(() => d.commit('Auto-Blend Layers', ops))
}

export function stackStatistics(ids: readonly string[], mode: OpArgs['layers.stack']['mode'], label: string): void {
  const d = store.doc
  if (!d || ids.length < 2) return
  void guarded(() => d.commit(`Statistics: ${label}`, [op('layers.stack', '', { ids: [...ids], mode, name: label })]))
}

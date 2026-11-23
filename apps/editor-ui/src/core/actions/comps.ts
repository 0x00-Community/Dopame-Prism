import { isGroup } from '../layerTree.ts'
import { store } from '../store.ts'
import { op, type EditOp } from '../ops.ts'
import type { LayerComp, LayerCompState, LayerNode } from '../types.ts'
import { guarded } from './internal.ts'

function capture(nodes: readonly LayerNode[]): Record<string, LayerCompState> {
  const out: Record<string, LayerCompState> = {}
  for (const n of nodes) {
    out[n.id] = { visible: n.visible, opacity: n.opacity, blend: n.blend_mode, x: n.bounds.x, y: n.bounds.y, style: n.style ?? null }
  }
  return out
}

function save(label: string, comps: readonly LayerComp[]): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit(label, [op('document.comps.set', '', { comps })]))
}

export function newLayerComp(): void {
  const doc = store.doc
  if (!doc) return
  const comps = doc.snapshot.comps ?? []
  const comp: LayerComp = { name: `Layer Comp ${comps.length + 1}`, visibility: true, position: true, appearance: true, layers: capture(doc.layers) }
  save('New Layer Comp', [...comps, comp])
}

export function updateLayerComp(index: number): void {
  const doc = store.doc
  const comps = doc?.snapshot.comps ?? []
  const comp = comps[index]
  if (!doc || !comp) return
  save('Update Layer Comp', comps.map((c, i) => (i === index ? { ...c, layers: capture(doc.layers) } : c)))
}

export function deleteLayerComp(index: number): void {
  const comps = store.doc?.snapshot.comps ?? []
  if (!comps[index]) return
  save('Delete Layer Comp', comps.filter((_, i) => i !== index))
}

export function applyLayerComp(index: number): void {
  const doc = store.doc
  const comp = doc?.snapshot.comps?.[index]
  if (!doc || !comp) return
  const ops: EditOp[] = []
  for (const n of doc.layers) {
    const s = comp.layers[n.id]
    if (!s) continue
    if (comp.visibility && s.visible !== n.visible) ops.push(op('layer.visibility.set', n.id, { visible: s.visible }))
    if (comp.appearance) {
      if (s.opacity !== n.opacity) ops.push(op('layer.opacity.set', n.id, { opacity: s.opacity }))
      if (s.blend !== n.blend_mode) ops.push(op('layer.blend.set', n.id, { mode: s.blend }))
      if (JSON.stringify(s.style) !== JSON.stringify(n.style ?? null)) ops.push(op('layer.style.set', n.id, { style: s.style }))
    }
    const dx = s.x - n.bounds.x
    const dy = s.y - n.bounds.y
    if (comp.position && !isGroup(n) && n.bounds.w > 0 && (dx !== 0 || dy !== 0)) ops.push(op('layer.translate', n.id, { dx, dy }))
  }
  store.set({ activeComp: index })
  if (ops.length > 0) void guarded(() => doc.commit('Apply Layer Comp', ops))
}

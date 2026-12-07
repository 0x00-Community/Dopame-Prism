import { ADJUST_LABELS, adjustArgs, defaultAdjustment } from '../../model/adjustments.ts'
import { arrangeStep, isGroup, NO_LOCKS, ownsPixels } from '../../model/layerTree.ts'
import { hasEffects, type StylePage } from '../../model/styles.ts'
import { store } from '../../state/store.ts'
import { recordStep } from '../../state/presets/macroStore.ts'
import { op, type EditOp } from '../../model/ops.ts'
import type { Adjustment, BlendIfWire, BlendMode, KnockoutWire, LayerNode, LayerStyleSpec, LockName, Rect } from '../../model/types.ts'
import { lockBlocks, guarded, layerIndex, topLevel } from '../core/internal.ts'
import { docState } from '../core/docState.ts'
import { viewport } from '../../platform/viewport.ts'
import { notify } from '../../state/notify.ts'
import type { DocumentSession } from '../../session/session.ts'
import { stylePixels } from './stylePixels.ts'
import { deleteSmartFilterMask } from './smartFilters.ts'

export function newLayer(doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const count = doc.layers.filter((n) => !isGroup(n)).length
  recordStep('New Layer', { kind: 'layer', command: 'new' })
  void guarded(() => doc.commit('New Layer', [op('layer.create', '', { name: `Layer ${count}`, index: layerIndex(doc, doc.activeLayerId) + 1 })]))
}

export function duplicateLayer(doc: DocumentSession | null = store.doc): void {
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  recordStep('Duplicate Layer', { kind: 'layer', command: 'duplicate' })
  void guarded(() => doc.commit('Duplicate Layer', [op('layer.duplicate', layer.id, { name: `${layer.name} copy` })]))
}

export function deleteLayer(id?: string, doc: DocumentSession | null = store.doc): void {
  if (!doc || doc.layers.length <= 1) return
  const ids = id ? [id] : doc.selectedTop
  if (ids.length === 0) return
  if (!id && doc.filterMaskTarget) {
    deleteSmartFilterMask(doc.activeLayerId)
    return
  }
  if (!id && doc.maskTarget && doc.activeLayer?.mask) {
    store.set({ dialog: 'maskRemove' })
    return
  }
  recordStep(ids.length > 1 ? 'Delete Layers' : 'Delete Layer', { kind: 'layer', command: 'delete' })
  void guarded(() => doc.commit(ids.length > 1 ? 'Delete Layers' : 'Delete Layer', ids.map((l) => op('layer.delete', l, {}))))
}

export function mergeDown(doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const top = doc.selectedTop
  if (top.length > 1) {
    recordStep('Merge Layers', { kind: 'layer', command: 'mergeDown' })
    void guarded(() => doc.commit('Merge Layers', [op('layer.merge', top[0]!, { with: top.slice(1) })]))
    return
  }
  if (doc.activeLayer?.kind === 'group') {
    recordStep('Merge Group', { kind: 'layer', command: 'mergeDown' })
    void guarded(() => doc.commit('Merge Group', [op('layer.merge', doc.activeLayerId, {})]))
    return
  }
  if (layerIndex(doc, doc.activeLayerId) <= 0) return
  recordStep('Merge Down', { kind: 'layer', command: 'mergeDown' })
  void guarded(() => doc.commit('Merge Down', [op('layer.merge_down', doc.activeLayerId, {})]))
}

export function mergeVisible(doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const visible = topLevel(doc).filter((n) => n.visible)
  if (visible.length < 2) return
  recordStep('Merge Visible', { kind: 'layer', command: 'mergeVisible' })
  void guarded(() => doc.commit('Merge Visible', [op('layer.merge', visible[0]!.id, { with: visible.slice(1).map((n) => n.id) })]))
}

export function stampVisible(doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const count = doc.layers.filter((n) => !isGroup(n)).length
  recordStep('Stamp Visible', { kind: 'layer', command: 'stampVisible' })
  void guarded(() => doc.commit('Stamp Visible', [op('layer.stamp', doc.activeLayerId, { name: `Layer ${count}` })]))
}

export function stampSelected(doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const top = doc.selectedTop
  if (top.length < 2) {
    const layer = doc.activeLayer
    if (!layer || layer.kind === 'group' || layer.kind === 'adjustment' || layerIndex(doc, layer.id) <= 0) return
    recordStep('Stamp Down', { kind: 'layer', command: 'stampSelected' })
    void guarded(() => doc.commit('Stamp Down', [op('layer.merge_down', layer.id, { keep: true })]))
    return
  }
  const name = doc.layers.find((n) => n.id === top[0])?.name ?? 'Layer'
  recordStep('Stamp Layers', { kind: 'layer', command: 'stampSelected' })
  void guarded(() => doc.commit('Stamp Layers', [op('layer.stamp', top[0]!, { with: top.slice(1), name: `${name} (merged)` })]))
}

export function flattenImage(doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const all = topLevel(doc)
  if (all.length === 0) return
  recordStep('Flatten Image', { kind: 'layer', command: 'flatten' })
  void guarded(() =>
    doc.commit('Flatten Image', [op('layer.merge', all[0]!.id, { with: all.slice(1).map((n) => n.id), background: [255, 255, 255], name: 'Background' })]),
  )
}

export function selectAllLayers(): void {
  const doc = store.doc
  if (!doc) return
  const nodes = doc.layers.filter((n, i) => !(i === 0 && n.name === 'Background'))
  const top = nodes[nodes.length - 1]
  if (top) doc.selectLayers(nodes.map((n) => n.id), top.id)
}

export function selectSimilarLayers(): void {
  const doc = store.doc
  const kind = doc?.activeLayer?.kind
  if (!doc || !kind) return
  doc.selectLayers(
    doc.layers.filter((n) => n.kind === kind).map((n) => n.id),
    doc.activeLayerId,
  )
}

export function hideLayers(): void {
  const doc = store.doc
  if (!doc) return
  const ids = doc.selectedTop
  if (ids.length === 0) return
  const visible = ids.some((id) => doc.layers.find((n) => n.id === id)?.visible === false)
  void guarded(() => doc.commit(visible ? 'Show Layers' : 'Hide Layers', ids.map((id) => op('layer.visibility.set', id, { visible }))))
}

export function setVisibility(id: string, visible: boolean): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit(visible ? 'Show Layer' : 'Hide Layer', [op('layer.visibility.set', id, { visible })]))
}

const amending = docState(() => ({ value: null as string | null }))

function layerValueOp(id: string, kind: 'opacity' | 'fill', value: number) {
  const v = Math.round(value * 100) / 100
  return kind === 'opacity' ? op('layer.opacity.set', id, { opacity: v }) : op('layer.fill.set', id, { fill: v })
}

export function previewLayerValue(id: string, kind: 'opacity' | 'fill', value: number): void {
  const doc = store.doc
  if (!doc) return
  const key = `${id}:${kind}`
  const state = amending(doc)
  const first = state.value !== key
  state.value = key
  void guarded(() => doc.commit(kind === 'opacity' ? 'Layer Opacity' : 'Fill Opacity', [layerValueOp(id, kind, value)], { amend: !first }))
}

export function commitLayerValue(id: string, kind: 'opacity' | 'fill', value: number): void {
  const doc = store.doc
  if (!doc) return
  const state = amending(doc)
  const amend = state.value === `${id}:${kind}`
  state.value = null
  const node = doc.layers.find((n) => n.id === id)
  const current = kind === 'opacity' ? node?.opacity : node?.fill
  if (!amend && current !== undefined && Math.abs(current - value) < 0.005) return
  void guarded(() => doc.commit(kind === 'opacity' ? 'Layer Opacity' : 'Fill Opacity', [layerValueOp(id, kind, value)], { amend }))
}

export function setOpacity(id: string, opacity: number): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Layer Opacity', [op('layer.opacity.set', id, { opacity: Math.round(opacity * 100) / 100 })]))
}

export function setBlend(id: string, mode: BlendMode | 'pass-through'): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Blending Change', [op('layer.blend.set', id, { mode })]))
}

export function renameLayer(id: string, name: string): void {
  const doc = store.doc
  const current = doc?.layers.find((n) => n.id === id)?.name
  if (doc && name.trim() && name.trim() !== current) void guarded(() => doc.commit('Rename Layer', [op('layer.rename', id, { name: name.trim() })]))
}

export function reorderLayer(id: string, index: number): void {
  const doc = store.doc
  if (!doc) return
  const clamped = Math.max(0, Math.min(doc.layers.length - 1, index))
  if (clamped === layerIndex(doc, id)) return
  void guarded(() => doc.commit('Layer Order', [op('layer.reorder', id, { index: clamped })]))
}

export function arrangeLayer(where: 'front' | 'forward' | 'backward' | 'back'): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const isBackground = (n: LayerNode) => n.parent_id === null && n.name === 'Background' && doc.layers[0]?.id === n.id
  if (isBackground(layer)) {
    notify('refusal', 'Could not arrange the Background layer.')
    return
  }
  const siblings = doc.layers.filter((n) => n.parent_id === layer.parent_id)
  const i = siblings.findIndex((n) => n.id === layer.id)
  const floor = siblings[0] && isBackground(siblings[0]) ? 1 : 0
  const top = siblings.length - 1
  const labels = { front: 'Bring to Front', forward: 'Bring Forward', backward: 'Send Backward', back: 'Send to Back' }
  if (where === 'forward' || where === 'backward') {
    const root = doc.layers.filter((n) => n.parent_id === null)
    const plan = arrangeStep(doc.layers, layer.id, where, root[0] && isBackground(root[0]) ? 1 : 0)
    if (plan) void guarded(() => doc.commit(labels[where], [op('layer.move', layer.id, { parent: plan.parent, index: plan.index })]))
    return
  }
  const index = where === 'front' ? top : floor
  if (index === i) return
  void guarded(() => doc.commit(labels[where], [op('layer.move', layer.id, { parent: layer.parent_id, index })]))
}

export function alignLayers(edge: 'top' | 'vcenter' | 'bottom' | 'left' | 'hcenter' | 'right'): void {
  const doc = store.doc
  if (!doc) return
  const layers = doc.selectedTop.map((id) => doc.layers.find((n) => n.id === id)).filter((n): n is LayerNode => !!n && n.bounds.w > 0 && n.bounds.h > 0)
  if (layers.length === 0) return
  if (lockBlocks(doc, ['position'], 'align the layers')) return
  const union = (rs: readonly Rect[]): Rect => {
    const x = Math.min(...rs.map((r) => r.x))
    const y = Math.min(...rs.map((r) => r.y))
    return { x, y, w: Math.max(...rs.map((r) => r.x + r.w)) - x, h: Math.max(...rs.map((r) => r.y + r.h)) - y }
  }
  const t = doc.selection ?? (layers.length > 1 ? union(layers.map((n) => n.bounds)) : { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height })
  const ops = layers.flatMap((n) => {
    const b = n.bounds
    let dx = 0
    let dy = 0
    if (edge === 'left') dx = t.x - b.x
    if (edge === 'right') dx = t.x + t.w - (b.x + b.w)
    if (edge === 'hcenter') dx = Math.round(t.x + t.w / 2 - (b.x + b.w / 2))
    if (edge === 'top') dy = t.y - b.y
    if (edge === 'bottom') dy = t.y + t.h - (b.y + b.h)
    if (edge === 'vcenter') dy = Math.round(t.y + t.h / 2 - (b.y + b.h / 2))
    return dx !== 0 || dy !== 0 ? [op('layer.translate', n.id, { dx, dy })] : []
  })
  if (ops.length === 0) return
  void guarded(() => doc.commit('Align', ops))
}

export function distributeLayers(edge: 'top' | 'vcenter' | 'bottom' | 'left' | 'hcenter' | 'right'): void {
  const doc = store.doc
  if (!doc) return
  const layers = doc.selectedTop.map((id) => doc.layers.find((n) => n.id === id)).filter((n): n is LayerNode => !!n && n.bounds.w > 0 && n.bounds.h > 0)
  if (layers.length < 3) {
    notify('refusal', 'Select three or more layers to distribute them.')
    return
  }
  if (lockBlocks(doc, ['position'], 'distribute the layers')) return
  const key = (b: Rect): number =>
    edge === 'left' ? b.x : edge === 'right' ? b.x + b.w : edge === 'hcenter' ? b.x + b.w / 2 : edge === 'top' ? b.y : edge === 'bottom' ? b.y + b.h : b.y + b.h / 2
  const sorted = [...layers].sort((a, b) => key(a.bounds) - key(b.bounds))
  const first = key(sorted[0]!.bounds)
  const step = (key(sorted[sorted.length - 1]!.bounds) - first) / (sorted.length - 1)
  const horizontal = edge === 'left' || edge === 'right' || edge === 'hcenter'
  const ops = sorted.flatMap((n, i) => {
    const d = Math.round(first + step * i - key(n.bounds))
    return d !== 0 ? [op('layer.translate', n.id, horizontal ? { dx: d, dy: 0 } : { dx: 0, dy: d })] : []
  })
  if (ops.length > 0) void guarded(() => doc.commit('Distribute', ops))
}

export function moveLayer(id: string, parent: string | null, index: number): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Layer Order', [op('layer.move', id, { parent, index })]))
}

export function groupLayer(empty = false): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const top = doc.selectedTop
  if (!empty && top.length > 1) {
    void guarded(() => doc.commit('Group Layers', [op('layer.group', top[0]!, { with: top.slice(1) })]))
    return
  }
  void guarded(() => doc.commit(empty ? 'New Group' : 'Group Layers', [op('layer.group', layer.id, empty ? { empty: true } : {})]))
}

export function newAdjustmentLayer(kind: Adjustment['kind'], doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const count = doc.layers.filter((n) => n.adjustment?.kind === kind).length + 1
  const name = `${ADJUST_LABELS[kind]} ${count}`
  const index = layerIndex(doc, doc.activeLayerId) + 1
  store.set((s) => ({ panels: { ...s.panels, properties: true }, tabs: { ...s.tabs, properties: 0 } }))
  recordStep(`New ${ADJUST_LABELS[kind]} Layer`, { kind: 'adjustmentLayer', adjKind: kind })
  void guarded(() => doc.commit(`New ${ADJUST_LABELS[kind]} Layer`, [op('adjustment.create', '', { ...adjustArgs(defaultAdjustment(kind)), name, index })]))
}

export function commitAdjustment(id: string, adj: Adjustment, doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  recordStep(`Modify ${ADJUST_LABELS[adj.kind]} Layer`, { kind: 'adjustmentEdit', adj })
  doc.previewAdjustment(id, adj)
  void guarded(() => doc.commit(`Modify ${ADJUST_LABELS[adj.kind]} Layer`, [op('adjustment.update', id, adjustArgs(adj))])).finally(() => doc.previewAdjustment(id, null))
}

export function openLayerStyle(page: StylePage = 'blending'): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  store.set({ dialog: 'layerStyle', stylePage: ownsPixels(layer) ? page : 'blending' })
}

export function previewLayerStyle(id: string, style: LayerStyleSpec, fill: number, opacity: number, first: boolean, blendIf: BlendIfWire | null = null, knockout?: KnockoutWire): Promise<void> {
  const doc = store.doc
  const layer = doc?.layers.find((n) => n.id === id)
  if (!doc || !layer) return Promise.resolve()
  const effects = ownsPixels(layer)
  const { spec, bin } = stylePixels(style, effects)
  const ops = [
    ...(effects ? [op('layer.style.set', id, { style: hasEffects(style) ? spec : null }), op('layer.fill.set', id, { fill: Math.round(fill * 100) / 100 })] : []),
    op('layer.opacity.set', id, { opacity: Math.round(opacity * 100) / 100 }),
    op('layer.blend_if.set', id, { blend_if: blendIf }),
    ...(knockout ? [op('layer.knockout.set', id, { knockout })] : []),
  ]
  return guarded(() => doc.commitPreview('Layer Style', ops, 'layer-style', { amend: !first, ...(bin ? { bin } : {}) })).then(() => undefined)
}

export function setFill(id: string, fill: number): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Fill Opacity', [op('layer.fill.set', id, { fill: Math.round(fill * 100) / 100 })]))
}

export function toggleLock(id: string, name: LockName): void {
  const doc = store.doc
  const node = doc?.layers.find((n) => n.id === id)
  if (!doc || !node) return
  const locks = { ...NO_LOCKS, ...node.locks, [name]: !(node.locks?.[name] ?? false) }
  void guarded(() => doc.commit(locks[name] ? 'Lock Layer' : 'Unlock Layer', [op('layer.locks.set', id, locks)]))
}

export function ungroupLayer(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (!isGroup(layer)) {
    notify('refusal', 'Ungroup Layers needs a layer group as the target.')
    return
  }
  void guarded(() => doc.commit('Ungroup Layers', [op('layer.ungroup', layer.id, {})]))
}

export function translateLayer(ids: string | readonly string[], dx: number, dy: number, onReceipt: () => void, part: 'layer' | 'mask' | 'vector_mask' = 'layer'): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const list = typeof ids === 'string' ? [ids] : ids
  const args = part === 'layer' ? { dx, dy } : { dx, dy, part }
  return guarded(() => doc.commit('Move', list.map((id) => op('layer.translate', id, args)), { onApply: onReceipt })).then(() => undefined)
}

export function toggleClippingMask(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const clipped = !layer.clipped
  void guarded(() => doc.commit(clipped ? 'Create Clipping Mask' : 'Release Clipping Mask', [op('layer.clip.set', layer.id, { clipped })])).finally(() => viewport.invalidate())
}

export function placeLayer(id: string, from: Rect, to: Rect): void {
  const doc = store.doc
  if (!doc || lockBlocks(doc, ['position'], 'transform it')) return
  if (from.w <= 0 || from.h <= 0 || to.w <= 0 || to.h <= 0) return
  if (to.w === from.w && to.h === from.h) {
    if (to.x === from.x && to.y === from.y) return
    void guarded(() => doc.commit('Move', [op('layer.translate', id, { dx: to.x - from.x, dy: to.y - from.y })]))
    return
  }
  const sx = to.w / from.w
  const sy = to.h / from.h
  const matrix = [sx, 0, 0, sy, to.x - from.x * sx, to.y - from.y * sy]
  void guarded(() => doc.commit('Free Transform', [op('layer.transform', id, { matrix, resample: 'bicubic' })]))
}

export function nudge(dx: number, dy: number): void {
  const doc = store.doc
  if (!doc || lockBlocks(doc, ['position'], 'use the move tool')) return
  void guarded(() => doc.commit('Nudge', doc.selectedTop.map((id) => op('layer.translate', id, { dx, dy }))))
}

export function cancelLayerStyle(): Promise<void> {
  const doc = store.doc
  return doc ? guarded(() => doc.dropPreview()) : Promise.resolve()
}

export function keepLayerStyle(style?: LayerStyleSpec, fill = 1, opacity = 1, blendIf: BlendIfWire | null = null, knockout?: KnockoutWire): void {
  if (style) recordStep('Set Layer Styles', { kind: 'layerStyle', style: hasEffects(style) ? style : null, fill, opacity, blendIf, ...(knockout ? { knockout } : {}) })
  store.doc?.keepPreview('layer-style')
}

export function applyLayerStyle(style: LayerStyleSpec | null, fill: number, opacity: number, blendIf: BlendIfWire | null = null, doc: DocumentSession | null = store.doc, knockout?: KnockoutWire): void {
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const effects = ownsPixels(layer)
  const wire = style ? stylePixels(style, effects) : null
  const spec = wire ? wire.spec : style
  const bin = wire?.bin
  const ops = [
    ...(effects ? [op('layer.style.set', layer.id, { style: spec }), op('layer.fill.set', layer.id, { fill: Math.round(fill * 100) / 100 })] : []),
    op('layer.opacity.set', layer.id, { opacity: Math.round(opacity * 100) / 100 }),
    op('layer.blend_if.set', layer.id, { blend_if: blendIf }),
    ...(knockout ? [op('layer.knockout.set', layer.id, { knockout })] : []),
  ]
  void guarded(() => doc.commit('Set Layer Styles', ops, bin ? { bin } : {})).finally(() => viewport.invalidate())
}

export function applyAdjustmentEdit(adj: Adjustment, doc: DocumentSession | null = store.doc): void {
  const layer = doc?.activeLayer
  if (!doc || !layer || layer.kind !== 'adjustment' || layer.adjustment?.kind !== adj.kind) {
    notify('refusal', `Select a ${ADJUST_LABELS[adj.kind]} adjustment layer to play this step.`)
    return
  }
  commitAdjustment(layer.id, adj, doc)
}

export function linkLayers(): void {
  const doc = store.doc
  if (!doc) return
  const ids = doc.selectedTop
  const node = doc.activeLayer
  const together = ids.length > 1 && ids.every((id) => {
    const link = doc.layers.find((n) => n.id === id)?.link
    return !!link && link === doc.layers.find((n) => n.id === ids[0])?.link
  })
  if (together || (ids.length === 1 && node?.link)) {
    void guarded(() => doc.commit('Unlink Layers', [op('layer.unlink', '', { ids })]))
    return
  }
  if (ids.length < 2) return
  void guarded(() => doc.commit('Link Layers', [op('layer.link', '', { ids })]))
}

export function selectLinkedLayers(): void {
  const doc = store.doc
  const active = doc?.activeLayer
  if (!doc || !active?.link) return
  doc.selectLayers(doc.withLinked([active.id]), active.id)
}

export function reverseLayers(): void {
  const doc = store.doc
  if (!doc) return
  const ids = doc.selectedTop
  const first = doc.layers.find((n) => n.id === ids[0])
  if (ids.length < 2 || !first || ids.some((id) => doc.layers.find((n) => n.id === id)?.parent_id !== first.parent_id)) {
    notify('refusal', 'Select two or more layers in the same group to reverse them.')
    return
  }
  const order = doc.layers.filter((n) => n.parent_id === first.parent_id).map((n) => n.id)
  const slots = order.map((id, i) => (ids.includes(id) ? i : -1)).filter((i) => i >= 0)
  const wanted = [...order]
  slots.forEach((slot, k) => (wanted[slot] = order[slots[slots.length - 1 - k]!]!))
  const current = [...order]
  const ops: EditOp[] = []
  for (let t = 0; t < wanted.length; t++) {
    const id = wanted[t]!
    const at = current.indexOf(id)
    if (at === t) continue
    current.splice(at, 1)
    current.splice(t, 0, id)
    ops.push(op('layer.move', id, { parent: first.parent_id, index: t }))
  }
  if (ops.length) void guarded(() => doc.commit('Reverse', ops))
}


export function deleteHiddenLayers(): void {
  const doc = store.doc
  if (!doc) return
  const byId = new Map(doc.layers.map((n) => [n.id, n]))
  const hiddenAbove = (n: { parent_id: string | null }): boolean => {
    for (let p = n.parent_id, guard = 0; p && guard <= doc.layers.length; guard++) {
      const parent = byId.get(p)
      if (!parent) return false
      if (!parent.visible) return true
      p = parent.parent_id
    }
    return false
  }
  const doomed = doc.layers.filter((n) => !n.visible && !hiddenAbove(n))
  if (doomed.length === 0) return
  if (doomed.length === doc.layers.length) {
    notify('refusal', 'Every layer is hidden; a document needs at least one layer.')
    return
  }
  void guarded(() => doc.commit('Delete Hidden Layers', doomed.map((n) => op('layer.delete', n.id, {}))))
}

export function findLayers(): void {
  store.set((s) => ({ layerFilter: { ...s.layerFilter, mode: 'name', on: true }, layerFilterFocus: true, panels: { ...s.panels, layers: true }, tabs: { ...s.tabs, layers: 0 } }))
}

export function isolateLayers(): void {
  store.set((s) => {
    const on = !(s.layerFilter.on && s.layerFilter.mode === 'selected')
    return { layerFilter: { ...s.layerFilter, mode: on ? 'selected' : 'kind', on }, panels: { ...s.panels, layers: true }, tabs: { ...s.tabs, layers: 0 } }
  })
}

export function setLayerColor(ids: readonly string[], color: import('../../model/types.ts').LayerColor): void {
  const doc = store.doc
  if (!doc || ids.length === 0) return
  void guarded(() => doc.commit('Layer Color', ids.map((id) => op('layer.color.set', id, { color }))))
}

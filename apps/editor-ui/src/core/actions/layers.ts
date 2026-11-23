import { ADJUST_LABELS, adjustArgs, defaultAdjustment } from '../adjustments.ts'
import { isGroup, NO_LOCKS, ownsPixels } from '../layerTree.ts'
import { hasEffects, type StylePage } from '../styles.ts'
import { store } from '../store.ts'
import { recordStep } from '../macroStore.ts'
import { op } from '../ops.ts'
import type { Adjustment, BlendMode, LayerNode, LayerStyleSpec, LockName, Rect } from '../types.ts'
import { viewport, lockBlocks, guarded, layerIndex, topLevel } from './internal.ts'

export function newLayer(): void {
  const doc = store.doc
  if (!doc) return
  const count = doc.layers.filter((n) => !isGroup(n)).length
  recordStep('New Layer', { kind: 'layer', command: 'new' })
  void guarded(() => doc.commit('New Layer', [op('layer.create', '', { name: `Layer ${count}`, index: layerIndex(doc, doc.activeLayerId) + 1 })]))
}

export function duplicateLayer(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  recordStep('Duplicate Layer', { kind: 'layer', command: 'duplicate' })
  void guarded(() => doc.commit('Duplicate Layer', [op('layer.duplicate', layer.id, { name: `${layer.name} copy` })]))
}

export function deleteLayer(id?: string): void {
  const doc = store.doc
  if (!doc || doc.layers.length <= 1) return
  const ids = id ? [id] : doc.selectedTop
  if (ids.length === 0) return
  recordStep(ids.length > 1 ? 'Delete Layers' : 'Delete Layer', { kind: 'layer', command: 'delete' })
  void guarded(() => doc.commit(ids.length > 1 ? 'Delete Layers' : 'Delete Layer', ids.map((l) => op('layer.delete', l, {}))))
}

// Cmd-E: Merge Layers when several are selected, otherwise Merge Down.
export function mergeDown(): void {
  const doc = store.doc
  if (!doc) return
  const top = doc.selectedTop
  if (top.length > 1) {
    recordStep('Merge Layers', { kind: 'layer', command: 'mergeDown' })
    void guarded(() => doc.commit('Merge Layers', [op('layer.merge', top[0]!, { with: top.slice(1) })]))
    return
  }
  // Merge Group: the group's contents become one layer with the group's opacity and mode.
  if (doc.activeLayer?.kind === 'group') {
    recordStep('Merge Group', { kind: 'layer', command: 'mergeDown' })
    void guarded(() => doc.commit('Merge Group', [op('layer.merge', doc.activeLayerId, {})]))
    return
  }
  if (layerIndex(doc, doc.activeLayerId) <= 0) return
  recordStep('Merge Down', { kind: 'layer', command: 'mergeDown' })
  void guarded(() => doc.commit('Merge Down', [op('layer.merge_down', doc.activeLayerId, {})]))
}

// Shift-Cmd-E: every visible layer into the topmost visible one; hidden layers stay.
export function mergeVisible(): void {
  const doc = store.doc
  if (!doc) return
  const visible = topLevel(doc).filter((n) => n.visible)
  if (visible.length < 2) return
  recordStep('Merge Visible', { kind: 'layer', command: 'mergeVisible' })
  void guarded(() => doc.commit('Merge Visible', [op('layer.merge', visible[0]!.id, { with: visible.slice(1).map((n) => n.id) })]))
}

// Layer > Flatten Image: one opaque Background over white; hidden layers are discarded.
export function flattenImage(): void {
  const doc = store.doc
  if (!doc) return
  const all = topLevel(doc)
  if (all.length === 0) return
  recordStep('Flatten Image', { kind: 'layer', command: 'flatten' })
  void guarded(() =>
    doc.commit('Flatten Image', [op('layer.merge', all[0]!.id, { with: all.slice(1).map((n) => n.id), background: [255, 255, 255], name: 'Background' })]),
  )
}

export function setVisibility(id: string, visible: boolean): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit(visible ? 'Show Layer' : 'Hide Layer', [op('layer.visibility.set', id, { visible })]))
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
  if (doc && name.trim()) void guarded(() => doc.commit('Rename Layer', [op('layer.rename', id, { name: name.trim() })]))
}

export function reorderLayer(id: string, index: number): void {
  const doc = store.doc
  if (!doc) return
  const clamped = Math.max(0, Math.min(doc.layers.length - 1, index))
  if (clamped === layerIndex(doc, id)) return
  void guarded(() => doc.commit('Layer Order', [op('layer.reorder', id, { index: clamped })]))
}

// Layer > Arrange: among the layer's siblings (bottom to top), never below the
// Background, which itself stays put (Photoshop's rules).
export function arrangeLayer(where: 'front' | 'forward' | 'backward' | 'back'): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const isBackground = (n: LayerNode) => n.parent_id === null && n.name === 'Background' && doc.layers[0]?.id === n.id
  if (isBackground(layer)) {
    store.set({ status: 'Could not arrange the Background layer.' })
    return
  }
  const siblings = doc.layers.filter((n) => n.parent_id === layer.parent_id)
  const i = siblings.findIndex((n) => n.id === layer.id)
  const floor = siblings[0] && isBackground(siblings[0]) ? 1 : 0
  const top = siblings.length - 1
  const index = where === 'front' ? top : where === 'back' ? floor : where === 'forward' ? Math.min(i + 1, top) : Math.max(i - 1, floor)
  if (index === i) return
  const labels = { front: 'Bring to Front', forward: 'Bring Forward', backward: 'Send Backward', back: 'Send to Back' }
  void guarded(() => doc.commit(labels[where], [op('layer.move', layer.id, { parent: layer.parent_id, index })]))
}

// Layer > Align / Distribute: to the selection's bounds when there is one, else
// across the selected layers' bounds (to the canvas for a single layer).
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

// Distribute: three or more layers, their centres (or edges) evenly spaced between the outermost two.
export function distributeLayers(edge: 'top' | 'vcenter' | 'bottom' | 'left' | 'hcenter' | 'right'): void {
  const doc = store.doc
  if (!doc) return
  const layers = doc.selectedTop.map((id) => doc.layers.find((n) => n.id === id)).filter((n): n is LayerNode => !!n && n.bounds.w > 0 && n.bounds.h > 0)
  if (layers.length < 3) {
    store.set({ status: 'Select three or more layers to distribute them.' })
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

// Layer > Group Layers (⌘G): wraps the active layer, or with `empty` adds a new
// group above it (the Layers panel folder button).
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

// Layer > New Adjustment Layer: a new layer above the active one with Photoshop's
// defaults and a reveal-all mask; the Properties panel then shows its settings.
export function newAdjustmentLayer(kind: Adjustment['kind']): void {
  const doc = store.doc
  if (!doc) return
  const count = doc.layers.filter((n) => n.adjustment?.kind === kind).length + 1
  const name = `${ADJUST_LABELS[kind]} ${count}`
  const index = layerIndex(doc, doc.activeLayerId) + 1
  store.set((s) => ({ panels: { ...s.panels, properties: true }, tabs: { ...s.tabs, properties: 0 } }))
  recordStep(`New ${ADJUST_LABELS[kind]} Layer`, { kind: 'adjustmentLayer', adjKind: kind })
  void guarded(() => doc.commit(`New ${ADJUST_LABELS[kind]} Layer`, [op('adjustment.create', '', { ...adjustArgs(defaultAdjustment(kind)), name, index })]))
}

// The Properties panel edits an adjustment layer live (previewAdjustment) and
// records a history step when a gesture ends.
export function commitAdjustment(id: string, adj: Adjustment): void {
  const doc = store.doc
  if (!doc) return
  doc.previewAdjustment(id, adj)
  void guarded(() => doc.commit(`Modify ${ADJUST_LABELS[adj.kind]} Layer`, [op('adjustment.update', id, adjustArgs(adj))])).finally(() => doc.previewAdjustment(id, null))
}

// Layer > Layer Style: opens the dialog on `page`; only layers with pixels have styles.
export function openLayerStyle(page: StylePage = 'blending'): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (!ownsPixels(layer)) {
    store.set({ status: `Could not open Layer Style because the target layer is ${isGroup(layer) ? 'a group' : 'an adjustment layer'}.` })
    return
  }
  store.set({ dialog: 'layerStyle', stylePage: page })
}

// The Layer Style dialog previews through commits: the first one is a new history
// step, the rest amend it, so the dialog leaves one "Layer Style" step (or none
// after Cancel, which undoes it).
export function previewLayerStyle(id: string, style: LayerStyleSpec, fill: number, opacity: number, first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const ops = [op('layer.style.set', id, { style: hasEffects(style) ? style : null }), op('layer.fill.set', id, { fill: Math.round(fill * 100) / 100 }), op('layer.opacity.set', id, { opacity: Math.round(opacity * 100) / 100 })]
  return guarded(() => doc.commit('Layer Style', ops, { amend: !first })).then(() => undefined)
}

export function setFill(id: string, fill: number): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Fill Opacity', [op('layer.fill.set', id, { fill: Math.round(fill * 100) / 100 })]))
}

// A Layers panel lock button: toggles one of the four locks (protocol §5.14).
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
    store.set({ status: 'Ungroup Layers needs a layer group as the target.' })
    return
  }
  void guarded(() => doc.commit('Ungroup Layers', [op('layer.ungroup', layer.id, {})]))
}

export function translateLayer(ids: string | readonly string[], dx: number, dy: number, onReceipt: () => void): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const list = typeof ids === 'string' ? [ids] : ids
  return guarded(() => doc.commit('Move', list.map((id) => op('layer.translate', id, { dx, dy })), { onApply: onReceipt })).then(() => undefined)
}

// Layer > Create / Release Clipping Mask (⌥⌘G): toggles the active layer's clipping
// to the layer below.
export function toggleClippingMask(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (layer.kind === 'group') {
    store.set({ status: 'Could not create the clipping mask because the layer is a group.' })
    return
  }
  const clipped = !layer.clipped
  void guarded(() => doc.commit(clipped ? 'Create Clipping Mask' : 'Release Clipping Mask', [op('layer.clip.set', layer.id, { clipped })])).finally(() => viewport.invalidate())
}

export function nudge(dx: number, dy: number): void {
  const doc = store.doc
  if (!doc || lockBlocks(doc, ['position'], 'use the move tool')) return
  void guarded(() => doc.commit('Nudge', doc.selectedTop.map((id) => op('layer.translate', id, { dx, dy }))))
}

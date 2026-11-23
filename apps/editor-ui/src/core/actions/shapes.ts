import { store } from '../store.ts'
import { op } from '../ops.ts'
import type { FillLayerWire, ShapeKind, ShapeSpecWire } from '../types.ts'
import { guarded, layerIndex } from './internal.ts'

// Layer > New Fill Layer: a Solid Color fill in the foreground colour, or a Gradient
// fill from the foreground to the background colour (Photoshop's defaults); the
// Properties panel edits it. With a selection the worker masks it to the selection.
export function newFillLayer(kind: 'solid' | 'gradient'): void {
  const doc = store.doc
  if (!doc) return
  const fg = store.state.fg
  const bg = store.state.bg
  const fill: FillLayerWire =
    kind === 'solid'
      ? { kind: 'solid', color: [fg[0], fg[1], fg[2]] }
      : { kind: 'gradient', from: [fg[0], fg[1], fg[2]], to: [bg[0], bg[1], bg[2]], style: 'linear', angle: 90, scale: 100, reverse: false }
  const base = kind === 'solid' ? 'Color Fill' : 'Gradient Fill'
  const count = doc.layers.filter((n) => n.fill_layer?.kind === kind).length + 1
  const index = layerIndex(doc, doc.activeLayerId) + 1
  store.set((s) => ({ panels: { ...s.panels, properties: true }, tabs: { ...s.tabs, properties: 0 } }))
  void guarded(() => doc.commit(`New Fill Layer`, [op('fill_layer.create', '', { fill, name: `${base} ${count}`, index })]))
}

export function updateFillLayer(id: string, fill: FillLayerWire): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Edit Fill Layer', [op('fill_layer.update', id, { fill })]))
}

const SHAPE_LABELS: Record<ShapeKind, string> = { rect: 'Rectangle', rounded_rect: 'Rounded Rectangle', ellipse: 'Ellipse' }

// Rectangle / Rounded Rectangle / Ellipse tools: a new shape layer above the active
// layer, filled with the foreground color (Photoshop's default fill).
export function createShape(kind: ShapeKind, box: { x: number; y: number; w: number; h: number }): void {
  const doc = store.doc
  if (!doc) return
  const fg = store.state.fg
  const count = doc.layers.filter((n) => n.shape?.kind === kind).length + 1
  const shape: ShapeSpecWire = { kind, ...box, fill: [fg[0], fg[1], fg[2]], ...(kind === 'rounded_rect' ? { radius: store.state.shapeRadius } : {}) }
  const index = layerIndex(doc, doc.activeLayerId) + 1
  void guarded(() => doc.commit(`${SHAPE_LABELS[kind]} Tool`, [op('shape.create', '', { shape, name: `${SHAPE_LABELS[kind]} ${count}`, index })]))
}

export function updateShape(id: string, shape: ShapeSpecWire): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Edit Shape', [op('shape.update', id, { shape })]))
}

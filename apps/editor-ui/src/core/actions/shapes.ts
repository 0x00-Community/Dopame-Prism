import { store } from '../store.ts'
import { op } from '../ops.ts'
import type { FillLayerWire, ShapeKind, ShapeSpecWire } from '../types.ts'
import { guarded, layerIndex } from './internal.ts'

export function newFillLayer(kind: 'solid' | 'gradient' | 'pattern'): void {
  const doc = store.doc
  if (!doc) return
  const fg = store.state.fg
  const bg = store.state.bg
  const pattern = store.state.patterns[0]
  if (kind === 'pattern' && !pattern) return
  const fill: FillLayerWire =
    kind === 'solid'
      ? { kind: 'solid', color: [fg[0], fg[1], fg[2]] }
      : kind === 'pattern'
        ? { kind: 'pattern', w: pattern!.w, h: pattern!.h, scale: 100, binary_index: 0 }
        : { kind: 'gradient', from: [fg[0], fg[1], fg[2]], to: [bg[0], bg[1], bg[2]], style: 'linear', angle: 90, scale: 100, reverse: false }
  const base = kind === 'solid' ? 'Color Fill' : kind === 'pattern' ? 'Pattern Fill' : 'Gradient Fill'
  const count = doc.layers.filter((n) => n.fill_layer?.kind === kind).length + 1
  const index = layerIndex(doc, doc.activeLayerId) + 1
  store.set((s) => ({ panels: { ...s.panels, properties: true }, tabs: { ...s.tabs, properties: 0 } }))
  const bin = kind === 'pattern' ? { bin: pattern!.rgba } : {}
  void guarded(() => doc.commit(`New Fill Layer`, [op('fill_layer.create', '', { fill, name: `${base} ${count}`, index })], bin))
}

export function updateFillLayer(id: string, fill: FillLayerWire, bin?: Uint8Array): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Edit Fill Layer', [op('fill_layer.update', id, { fill })], bin ? { bin } : {}))
}

const SHAPE_LABELS: Record<ShapeKind, string> = { rect: 'Rectangle', rounded_rect: 'Rounded Rectangle', ellipse: 'Ellipse', polygon: 'Polygon', line: 'Line' }

export function createShape(kind: ShapeKind, box: { x: number; y: number; w: number; h: number }): void {
  const doc = store.doc
  if (!doc) return
  const fg = store.state.fg
  const count = doc.layers.filter((n) => n.shape?.kind === kind).length + 1
  const radius = store.state.shapeRadius
  if (kind === 'rect' && radius > 0) kind = 'rounded_rect'
  const extra =
    kind === 'rounded_rect'
      ? { radius: radius > 0 ? radius : 10 }
      : kind === 'polygon'
        ? { sides: store.state.shapeSides, star: store.state.shapeStar }
        : kind === 'line'
          ? { weight: store.state.lineWeight }
          : {}
  const pick = store.state.shapeFill
  const fill = pick === 'foreground' ? ([fg[0], fg[1], fg[2]] as const) : pick
  const stroke = store.state.shapeStroke
  if (!fill && !stroke) {
    store.set({ status: 'Choose a fill or a stroke for the shape.' })
    return
  }
  const shape: ShapeSpecWire = { kind, ...box, fill, ...(stroke ? { stroke } : {}), ...extra }
  const index = layerIndex(doc, doc.activeLayerId) + 1
  void guarded(() => doc.commit(`${SHAPE_LABELS[kind]} Tool`, [op('shape.create', '', { shape, name: `${SHAPE_LABELS[kind]} ${count}`, index })]))
}

export function updateShape(id: string, shape: ShapeSpecWire): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Edit Shape', [op('shape.update', id, { shape })]))
}

import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { FillLayerWire, ShapeKind, ShapeSpecWire, Subpath } from '../../model/types.ts'
import { allShapes, fitShape, saveUserShapes, shapeFromSubpaths, type CustomShape } from '../../state/presets/customShapes.ts'
import { pathOf } from '../../model/paths.ts'
import { isSimple, resolveGradient, type GradientDef } from '../../model/gradient.ts'
import type { Pattern } from '../../model/patterns.ts'
import { guarded, layerIndex } from '../core/internal.ts'
import { notify } from '../../state/notify.ts'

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

export function gradientFill(def: GradientDef, reverse = false): FillLayerWire {
  const fg = store.state.fg
  const bg = store.state.bg
  const g = resolveGradient(def, reverse, fg, bg)
  const first = g.colors[0]!.color
  const last = g.colors[g.colors.length - 1]!.color
  const base = { kind: 'gradient' as const, style: 'linear' as const, angle: 90, scale: 100, reverse: false, from: [first[0], first[1], first[2]] as const, to: [last[0], last[1], last[2]] as const }
  if (isSimple(g)) return { ...base, from_opacity: g.opacities[0]!.opacity, to_opacity: g.opacities[1]!.opacity }
  return {
    ...base,
    stops: g.colors.map((s) => ({ at: s.at, mid: s.mid, color: [s.color[0], s.color[1], s.color[2]] as const })),
    opacity_stops: g.opacities.map((s) => ({ at: s.at, mid: s.mid, opacity: s.opacity })),
  }
}

export function patternFill(pattern: Pattern): FillLayerWire {
  return { kind: 'pattern', w: pattern.w, h: pattern.h, scale: 100, binary_index: 0 }
}

export function newPresetFillLayer(name: string, fill: FillLayerWire, bin?: Uint8Array): void {
  const doc = store.doc
  if (!doc) return
  const index = layerIndex(doc, doc.activeLayerId) + 1
  void guarded(() => doc.commit('New Fill Layer', [op('fill_layer.create', '', { fill, name, index })], bin ? { bin } : {}))
}

export function placeCustomShape(id: string): void {
  const doc = store.doc
  if (!doc) return
  store.set({ customShape: id })
  const shape = currentCustomShape()
  const w0 = doc.snapshot.width * 0.5
  const h0 = doc.snapshot.height * 0.5
  const w = shape.aspect >= w0 / h0 ? w0 : h0 * shape.aspect
  const h = shape.aspect >= w0 / h0 ? w0 / shape.aspect : h0
  createCustomShape({ x: Math.round((doc.snapshot.width - w) / 2), y: Math.round((doc.snapshot.height - h) / 2), w: Math.round(w), h: Math.round(h) })
}

export function updateFillLayer(id: string, fill: FillLayerWire, bin?: Uint8Array): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Edit Fill Layer', [op('fill_layer.update', id, { fill })], bin ? { bin } : {}))
}

const SHAPE_LABELS: Record<ShapeKind, string> = { rect: 'Rectangle', rounded_rect: 'Rounded Rectangle', ellipse: 'Ellipse', polygon: 'Polygon', line: 'Line', triangle: 'Triangle' }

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
      : kind === 'triangle'
        ? store.state.triangleRadius > 0
          ? { radius: store.state.triangleRadius }
          : {}
        : kind === 'polygon'
        ? { sides: store.state.shapeSides, star: store.state.shapeStar }
        : kind === 'line'
          ? { weight: store.state.lineWeight }
          : {}
  const pick = store.state.shapeFill
  const fill = pick === 'foreground' ? ([fg[0], fg[1], fg[2]] as const) : pick
  const stroke = store.state.shapeStroke
  if (!fill && !stroke) {
    notify('refusal', 'Choose a fill or a stroke for the shape.')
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

export function currentCustomShape(): CustomShape {
  const shapes = allShapes(store.state.userShapes)
  return shapes.find((s) => s.id === store.state.customShape) ?? shapes[0]!
}

export function createCustomShape(box: { x: number; y: number; w: number; h: number }): void {
  const doc = store.doc
  if (!doc) return
  const shape = currentCustomShape()
  const fg = store.state.fg
  const subpaths: Subpath[] = fitShape(shape, box)
  const count = doc.layers.filter((n) => n.name.startsWith(`${shape.name} `)).length + 1
  const index = layerIndex(doc, doc.activeLayerId) + 1
  const fill: FillLayerWire = { kind: 'solid', color: [fg[0], fg[1], fg[2]] }
  void guarded(() => doc.commit('Custom Shape Tool', [op('fill_layer.create', '', { fill, name: `${shape.name} ${count}`, index, vector_mask: { subpaths } })])).then((receipt) => {
    const made = receipt?.affected.created[0]
    if (made) store.set({ activePath: `vm:${made}`, penSubpath: null, pathAnchor: null })
  })
}

export function defineCustomShape(name: string): void {
  const doc = store.doc
  if (!doc) return
  const path = pathOf(doc.snapshot.paths, store.state.activePath, doc.activeLayerId)
  if (!path) {
    notify('refusal', 'Select a path or a vector mask first.')
    return
  }
  const shape = shapeFromSubpaths(`user-${Date.now().toString(36)}`, name, path.subpaths)
  if (!shape) {
    store.set({ status: 'The path has no area to make a shape from.' })
    return
  }
  const next = [...store.state.userShapes, shape]
  saveUserShapes(next)
  store.set({ userShapes: next, customShape: shape.id, status: `Defined custom shape "${name}".` })
}

export function deleteCustomShape(id: string): void {
  const next = store.state.userShapes.filter((s) => s.id !== id)
  saveUserShapes(next)
  store.set({ userShapes: next, ...(store.state.customShape === id ? { customShape: 'heart' } : {}) })
}

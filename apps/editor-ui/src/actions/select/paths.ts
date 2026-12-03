import { subpathBounds, vectorCoverage } from '../../paint/vectorCoverage.ts'
import { corner, curvatureAnchors, deleteAnchor, fitFreeform, flatten, pathOf, roundAnchor, smooth, type CurvePoint } from '../../model/paths.ts'
import { DabPath, DabShaper, FULL_PEN, hasDynamics } from '../../paint/dabs.ts'
import { effectiveLocks } from '../../model/layerTree.ts'
import { store, type SelectionMode } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { LockName, Rect, Rgb, Subpath } from '../../model/types.ts'
import { guarded, channelArg, backgroundFill } from '../core/internal.ts'
import { docState } from '../core/docState.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'
import { selectionOp } from './selection.ts'

export function penAnchor(x: number, y: number, handle: { x: number; y: number } | null, close: boolean): void {
  const doc = store.doc
  if (!doc) return
  const path = pathOf(doc.snapshot.paths, store.state.activePath, doc.activeLayerId)
  const anchor = roundAnchor(handle ? smooth(x, y, handle.x, handle.y) : corner(x, y))
  const index = store.state.penSubpath
  const subpaths = [...(path?.subpaths ?? [])]
  let label = 'Add Anchor Point'
  let next: number | null = index
  if (path && index !== null && subpaths[index] && !subpaths[index]!.closed) {
    const sp = subpaths[index]!
    if (close) {
      const anchors = [...sp.anchors]
      if (handle) anchors[0] = roundAnchor(smooth(anchors[0]![0], anchors[0]![1], handle.x, handle.y))
      subpaths[index] = { closed: true, anchors }
      label = 'Close Path'
      next = null
    } else subpaths[index] = { closed: false, anchors: [...sp.anchors, anchor] }
  } else {
    subpaths.push({ closed: false, anchors: [anchor] })
    next = subpaths.length - 1
    if (!path) label = 'Work Path'
  }
  const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
  const args = path ? { path_id: path.id, subpaths } : { subpaths }
  void guarded(() => doc.commit(label, [op('path.set', '', args)])).then(() => {
    const made = path ? path.id : (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))?.id
    store.set({ activePath: made ?? null, penSubpath: next })
    viewport.invalidate()
  })
}

export function freeformPath(points: readonly number[], closed: boolean, tolerance: number): void {
  const doc = store.doc
  if (!doc || points.length < 4) return
  const anchors = fitFreeform(points, tolerance, closed)
  if (anchors.length < 2) return
  const path = pathOf(doc.snapshot.paths, store.state.activePath, doc.activeLayerId)
  const subpaths = [...(path?.subpaths ?? []), { closed, anchors }]
  const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
  const args = path ? { path_id: path.id, subpaths } : { subpaths }
  void guarded(() => doc.commit(path ? 'Freeform Pen' : 'Work Path', [op('path.set', '', args)])).then(() => {
    const made = path ? path.id : (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))?.id
    store.set({ activePath: made ?? null, penSubpath: null })
    viewport.invalidate()
  })
}

const pathPreview = docState(() => ({ live: null as { id: string; drawn: Rect | null } | null, curvature: Promise.resolve() as Promise<void> }))

const unite = (a: Rect | null, b: Rect | null): Rect | null => {
  if (!a || !b) return a ?? b
  const x = Math.min(a.x, b.x)
  const y = Math.min(a.y, b.y)
  return { x, y, w: Math.max(a.x + a.w, b.x + b.w) - x, h: Math.max(a.y + a.h, b.y + b.h) - y }
}

export function previewPath(id: string, subpaths: readonly Subpath[], label: string): void {
  void label
  store.set({ pathPreview: subpaths })
  const doc = store.doc
  if (!doc || !id.startsWith('vm:')) return
  const layer = doc.layers.find((n) => `vm:${n.id}` === id)
  const vm = layer?.vector_mask
  if (!layer || !vm || layer.mask || !vm.enabled || vm.feather > 0 || vm.density < 1) return
  const state = pathPreview(doc)
  if (!state.live || state.live.id !== id) state.live = { id, drawn: subpathBounds(vm.subpaths) }
  const live = state.live
  const want = unite(live.drawn, subpathBounds(subpaths))
  if (!want) return
  const x = Math.max(0, want.x)
  const y = Math.max(0, want.y)
  const rect = { x, y, w: Math.min(doc.snapshot.width, want.x + want.w) - x, h: Math.min(doc.snapshot.height, want.y + want.h) - y }
  const bytes = vectorCoverage(subpaths, rect, vm.invert)
  if (!bytes) return
  doc.display.uploadMask(layer.id, rect, bytes, vm.invert ? 255 : 0)
  live.drawn = unite(live.drawn, rect)
  viewport.invalidate()
}

export function editPath(id: string, subpaths: readonly Subpath[], label: string): void {
  const doc = store.doc
  if (!doc) return
  const state = pathPreview(doc)
  if (state.live?.id === id) state.live = null
  void guarded(() => doc.commit(label, [op('path.set', '', { path_id: id, subpaths })])).then(() => viewport.invalidate())
}

export function deletePathAnchor(): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, store.state.activePath, doc.activeLayerId) : null
  const ref = store.state.pathAnchor
  if (!doc || !path || !ref || !path.subpaths[ref.subpath]?.anchors[ref.index]) return
  const subpaths = deleteAnchor(path.subpaths, ref)
  store.set({ pathAnchor: null, penSubpath: null })
  if (subpaths.length === 0) return deletePath(path.id)
  editPath(path.id, subpaths, 'Delete Anchor Point')
}

export function penFinish(): void {
  store.set({ penSubpath: null, curvature: null })
}

export function curvatureSubpaths(points: readonly CurvePoint[], closed: boolean): Subpath[] {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, store.state.activePath, doc.activeLayerId) : null
  const subpaths = [...(path?.subpaths ?? [])]
  const cur = store.state.curvature
  const sp: Subpath = { closed, anchors: curvatureAnchors(points, closed).map(roundAnchor) }
  if (cur && cur.subpath >= 0 && cur.subpath < subpaths.length) subpaths[cur.subpath] = sp
  else subpaths.push(sp)
  return subpaths
}

export function curvatureCommit(points: readonly CurvePoint[], closed: boolean, label: string): void {
  const doc = store.doc
  if (!doc || points.length === 0) return
  const cur = store.state.curvature
  store.set({ curvature: { path: cur?.path ?? null, subpath: cur?.subpath ?? -1, points }, pathPreview: null })
  const state = pathPreview(doc)
  state.curvature = state.curvature.then(async () => {
    if (store.doc !== doc) return
    const path = pathOf(doc.snapshot.paths, store.state.activePath, doc.activeLayerId)
    const subpaths = curvatureSubpaths(points, closed)
    const at = store.state.curvature?.subpath ?? -1
    const index = at >= 0 && at < (path?.subpaths.length ?? 0) ? at : subpaths.length - 1
    const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
    const args = path ? { path_id: path.id, subpaths } : { subpaths }
    await guarded(() => doc.commit(path ? label : 'Work Path', [op('path.set', '', args)]))
    const made = path ? path.id : (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))?.id
    const latest = store.state.curvature?.points ?? points
    store.set({ activePath: made ?? null, penSubpath: closed ? null : index, curvature: closed ? null : { path: made ?? null, subpath: index, points: latest } })
    viewport.invalidate()
  })
}

export function selectPath(id: string | null): void {
  store.set({ activePath: id, penSubpath: null, pathAnchor: null, curvature: null })
}

export function selectionFromPath(id = store.state.activePath, mode: SelectionMode = 'replace'): void {
  const doc = store.doc
  if (!doc || !id) return
  void selectionOp('Make Selection', 'selection.from_path', { path_id: id, mode })
}

export function fillPath(id = store.state.activePath): void {
  const doc = store.doc
  const layer = doc && guardLayer(doc, { group: 'fill the path', text: 'filling it', locks: { verb: 'fill the path', refuse: ['pixels'] }, mask: 'Fill Path does not work on a layer mask yet.' })
  if (!doc || !layer || !id) return
  void guarded(() => doc.commit('Fill Path', [op('path.fill', layer.id, { path_id: id, color: [...store.state.fg, 255] })]))
}

export type StrokePathTool = 'brush' | 'pencil' | 'eraser'

function densify(line: readonly number[], step: number): number[] {
  const out = line.slice(0, 2)
  for (let i = 2; i + 1 < line.length; i += 2) {
    const x0 = line[i - 2]!
    const y0 = line[i - 1]!
    const n = Math.max(1, Math.ceil(Math.hypot(line[i]! - x0, line[i + 1]! - y0) / step))
    for (let k = 1; k <= n; k++) out.push(x0 + ((line[i]! - x0) * k) / n, y0 + ((line[i + 1]! - y0) * k) / n)
  }
  return out
}

export function strokePath(id = store.state.activePath, tool: StrokePathTool = 'brush', simulate = false): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, id, doc.activeLayerId) : null
  const eraser = tool === 'eraser'
  const refuse: LockName[] = ['pixels']
  const layer = doc && guardLayer(doc, { group: 'stroke the path', text: eraser ? 'erasing it' : 'painting on it', locks: { verb: 'stroke the path', refuse } })
  if (!doc || !path || !layer) return
  const base = eraser ? store.state.eraser : tool === 'pencil' ? { ...store.state.brush, hardness: 1 } : store.state.brush
  const onMask = doc.maskTarget || !!doc.channelTarget
  const paintsBg = eraser && !onMask && (backgroundFill(doc, layer.id) !== null || effectiveLocks(doc.layers, layer.id).transparent)
  const color: Rgb = paintsBg || (eraser && onMask) ? [...store.state.bg] : [...store.state.fg]
  const shaper = hasDynamics(base) ? new DabShaper(base, Math.random, base.size) : null
  const tip = base.roundness >= 1 ? {} : { angle: base.angle, roundness: base.roundness }
  const dabs: number[] = []
  for (const raw of flatten(path.subpaths)) {
    const line = simulate ? densify(raw, 2) : raw
    const along = [0]
    for (let i = 2; i + 1 < line.length; i += 2) along.push(along[along.length - 1]! + Math.hypot(line[i]! - line[i - 2]!, line[i + 1]! - line[i - 1]!))
    const total = along[along.length - 1]! || 1
    const run = new DabPath(base.size * (base.roundness < 1 ? base.roundness : 1), base.spacing, shaper ? shaper.sizeScale.bind(shaper) : null)
    for (let i = 0; i + 1 < line.length; i += 2) {
      const pen = simulate ? { pressure: Math.max(0, Math.sin((Math.PI * along[i / 2]!) / total)), tiltX: 0, tiltY: 0, twist: 0 } : FULL_PEN
      const added = run.add(line[i]!, line[i + 1]!, pen)
      if (shaper) shaper.apply(added, run.recent)
    }
    dabs.push(...run.all)
  }
  if (dabs.length === 0) return
  const kind = paintsBg ? ('brush' as const) : tool
  const shapes = shaper ? shaper.wire() : {}
  const args = { tool: kind, color, size: base.size, hardness: base.hardness, ...tip, opacity: base.opacity, flow: base.flow, clip: null, dabs, ...shapes, ...channelArg(doc) }
  void guarded(() => doc.commit('Stroke Path', [op('stroke.apply', layer.id, args)]))
}

export function pathFromSelection(tolerance = 2): void {
  const doc = store.doc
  if (!doc?.selection) return
  const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
  void guarded(() => doc.commit('Make Work Path', [op('path.from_selection', '', { tolerance })])).then(() => {
    const made = (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))
    if (made) store.set({ activePath: made.id, penSubpath: null })
    viewport.invalidate()
  })
}

export function deletePath(id = store.state.activePath): void {
  const doc = store.doc
  if (!doc || !id) return
  void selectionOp('Delete Path', 'path.delete', { path_id: id }).then(() => {
    if (store.state.activePath === id) store.set({ activePath: null, penSubpath: null })
  })
}

export function renamePath(id: string, name: string): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, id, doc.activeLayerId) : null
  if (!doc || !path || !name || path.name === name) return
  void selectionOp('Rename Path', 'path.rename', { path_id: id, name })
}

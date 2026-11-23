import { corner, deleteAnchor, fitFreeform, flatten, pathOf, roundAnchor, smooth } from '../paths.ts'
import { DabPath } from '../../tools/dabs.ts'
import { store, type SelectionMode } from '../store.ts'
import { op } from '../ops.ts'
import type { Rgb, Subpath } from '../types.ts'
import { viewport, guarded, channelArg } from './internal.ts'
import { guardLayer } from './guard.ts'
import { selectionOp } from './selection.ts'

export function penAnchor(x: number, y: number, handle: { x: number; y: number } | null, close: boolean): void {
  const doc = store.doc
  if (!doc) return
  const path = pathOf(doc.snapshot.paths, store.state.activePath)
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
  const path = pathOf(doc.snapshot.paths, store.state.activePath)
  const subpaths = [...(path?.subpaths ?? []), { closed, anchors }]
  const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
  const args = path ? { path_id: path.id, subpaths } : { subpaths }
  void guarded(() => doc.commit(path ? 'Freeform Pen' : 'Work Path', [op('path.set', '', args)])).then(() => {
    const made = path ? path.id : (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))?.id
    store.set({ activePath: made ?? null, penSubpath: null })
    viewport.invalidate()
  })
}

export function editPath(id: string, subpaths: readonly Subpath[], label: string): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit(label, [op('path.set', '', { path_id: id, subpaths })])).then(() => viewport.invalidate())
}

export function deletePathAnchor(): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, store.state.activePath) : null
  const ref = store.state.pathAnchor
  if (!doc || !path || !ref || !path.subpaths[ref.subpath]?.anchors[ref.index]) return
  const subpaths = deleteAnchor(path.subpaths, ref)
  store.set({ pathAnchor: null, penSubpath: null })
  if (subpaths.length === 0) return deletePath(path.id)
  editPath(path.id, subpaths, 'Delete Anchor Point')
}

export function penFinish(): void {
  store.set({ penSubpath: null })
}

export function selectPath(id: string | null): void {
  store.set({ activePath: id, penSubpath: null, pathAnchor: null })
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

export function strokePath(id = store.state.activePath): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, id) : null
  const layer = doc && guardLayer(doc, { group: 'stroke the path', text: 'painting on it', locks: { verb: 'stroke the path', refuse: ['pixels'] } })
  if (!doc || !path || !layer) return
  const { size, hardness, opacity, flow } = store.state.brush
  const dabs: number[] = []
  for (const line of flatten(path.subpaths)) {
    const run = new DabPath(size)
    for (let i = 0; i + 1 < line.length; i += 2) run.add(line[i]!, line[i + 1]!)
    dabs.push(...run.all)
  }
  if (dabs.length === 0) return
  const args = { tool: 'brush' as const, color: [...store.state.fg] as Rgb, size, hardness, opacity, flow, clip: null, dabs, ...channelArg(doc) }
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
  const path = doc ? pathOf(doc.snapshot.paths, id) : null
  if (!doc || !path || !name || path.name === name) return
  void selectionOp('Rename Path', 'path.rename', { path_id: id, name })
}

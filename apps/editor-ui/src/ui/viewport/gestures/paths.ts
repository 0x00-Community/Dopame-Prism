import * as actions from '../../../actions/index.ts'
import {
  deleteAnchor,
  hitAnchor,
  hitHandle,
  hitSubpath,
  moveAnchor,
  moveHandle,
  moveSubpath,
  pathOf,
  hitSegment,
  insertAnchor,
  convertAnchor,
} from '../../../model/paths.ts'
import type { CurvePoint } from '../../../model/paths.ts'
import type { TextPath } from '../../../model/types.ts'
import { store } from '../../../state/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'
import { typePathMarker } from './text.ts'

function typedPath(d: GestureContext['d'], path: { readonly type_path?: string }) {
  const owner = path.type_path ? d.layers.find((n) => n.id === path.type_path) : undefined
  const spec = owner?.text
  if (!owner || !spec?.path) return null
  const tp = spec.path
  return { preview: (subpaths: TextPath['subpaths']) => actions.previewTypePath(owner.id, { ...spec, path: { ...tp, subpaths } }) }
}

export function pathSelect(ctx: GestureContext): Gesture | null {
  const marker = typePathMarker(ctx)
  if (marker) return marker
  const { d, canvas, active, start } = ctx
  const tol = 6 / d.view.zoom
  let path = pathOf(d.snapshot.paths, store.state.activePath, d.activeLayerId)
  if (!path || hitSubpath(path.subpaths, start.x, start.y, tol) === null) {
    const under = [...(d.snapshot.paths ?? [])].reverse().find((p) => hitSubpath(p.subpaths, start.x, start.y, tol) !== null)
    if (under) {
      actions.selectPath(under.id)
      path = under
    }
  }
  if (!path) return null
  const base = path.subpaths
  const id = path.id
  let edit: ((dx: number, dy: number, alt: boolean) => typeof base) | null = null
  let label = 'Drag Path'
  if (active === 'directSelect') {
    const handle = hitHandle(base, store.state.pathAnchor, start.x, start.y, tol)
    const anchor = handle ? store.state.pathAnchor : hitAnchor(base, start.x, start.y, tol)
    store.set({ pathAnchor: anchor })
    if (handle && anchor) {
      label = 'Drag Handle'
      edit = (dx, dy, alt) => {
        const a = base[anchor.subpath]!.anchors[anchor.index]!
        const [hx, hy] = handle === 'out' ? [a[4], a[5]] : [a[2], a[3]]
        return moveHandle(base, anchor, handle, hx + dx, hy + dy, alt)
      }
    } else if (anchor) {
      label = 'Drag Anchor Point'
      edit = (dx, dy) => moveAnchor(base, anchor, dx, dy)
    }
  } else {
    const s = hitSubpath(base, start.x, start.y, tol)
    if (s !== null) edit = (dx, dy) => moveSubpath(base, s, dx, dy)
  }
  if (!edit) return null
  let preview: typeof base | null = null
  const typed = typedPath(d, path)
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      preview = edit!(p.x - start.x, p.y - start.y, ev.altKey)
      actions.previewPath(id, preview, label)
      if (typed) typed.preview(preview)
    },
    up: () => {
      store.set({ pathPreview: null })
      if (typed) actions.commitTypePath(label)
      else if (preview) actions.editPath(id, preview, label)
    },
  }
}

export function editAnchor(ctx: GestureContext): Gesture | null {
  const { d, canvas, active, start } = ctx
  const tol = 6 / d.view.zoom
  let path = pathOf(d.snapshot.paths, store.state.activePath, d.activeLayerId)
  if (!path || (hitSubpath(path.subpaths, start.x, start.y, tol) === null && !hitAnchor(path.subpaths, start.x, start.y, tol))) {
    const under = [...(d.snapshot.paths ?? [])].reverse().find((p) => hitSubpath(p.subpaths, start.x, start.y, tol) !== null)
    if (under) {
      actions.selectPath(under.id)
      path = under
    }
  }
  if (!path) return null
  const base = path.subpaths
  const id = path.id
  if (active === 'addAnchor') {
    const seg = hitSegment(base, start.x, start.y, tol)
    if (seg) actions.editPath(id, insertAnchor(base, seg), 'Add Anchor Point')
    return null
  }
  const anchor = hitAnchor(base, start.x, start.y, tol)
  if (active === 'deleteAnchor') {
    if (!anchor) return null
    const next = deleteAnchor(base, anchor)
    if (next.length === 0) actions.deletePath(id)
    else actions.editPath(id, next, 'Delete Anchor Point')
    store.set({ pathAnchor: null })
    return null
  }
  const handle = hitHandle(base, store.state.pathAnchor, start.x, start.y, tol)
  const ref = handle ? store.state.pathAnchor : anchor
  if (!ref) return null
  store.set({ pathAnchor: ref })
  const typed = typedPath(d, path)
  let preview: typeof base | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      if (Math.hypot(p.cssX - start.cssX, p.cssY - start.cssY) < 3) return
      preview = handle ? moveHandle(base, ref, handle, p.x, p.y, true) : convertAnchor(base, ref, { x: p.x, y: p.y })
      actions.previewPath(id, preview, handle ? 'Drag Handle' : 'Convert Point')
      typed?.preview(preview)
    },
    up: () => {
      store.set({ pathPreview: null })
      if (typed && preview) actions.commitTypePath(handle ? 'Drag Handle' : 'Convert Point')
      else actions.editPath(id, preview ?? convertAnchor(base, ref, null), handle ? 'Drag Handle' : 'Convert Point')
    },
  }
}

export function pen(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const pathNow = pathOf(d.snapshot.paths, store.state.activePath, d.activeLayerId)
  const open = store.state.penSubpath !== null ? pathNow?.subpaths[store.state.penSubpath] : undefined
  const first = open && !open.closed && open.anchors.length > 1 ? open.anchors[0]! : null
  const hitFirst = !!first && Math.hypot(first[0] - start.x, first[1] - start.y) * d.view.zoom <= 6
  const at = hitFirst && first ? { x: first[0], y: first[1] } : { x: start.x, y: start.y }
  let handle: { x: number; y: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      if (!handle && Math.hypot(p.cssX - start.cssX, p.cssY - start.cssY) < 3) return
      handle = { x: p.x, y: p.y }
      store.set({ penDrag: { x: at.x, y: at.y, hx: p.x, hy: p.y } })
    },
    up: () => {
      store.set({ penDrag: null })
      actions.penAnchor(at.x, at.y, handle, hitFirst)
    },
  }
}

const DOUBLE_MS = 400
let lastClick: { index: number; at: number } | null = null

export function curvaturePen(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const cur = store.state.curvature
  const path = pathOf(d.snapshot.paths, store.state.activePath, d.activeLayerId)
  const sp = cur && path && cur.path === path.id ? path.subpaths[cur.subpath] : undefined
  const live = cur !== null && (cur.path === null || cur.path === path?.id) && !sp?.closed
  if (!live && cur) store.set({ curvature: null, penSubpath: null })
  const points: CurvePoint[] = live ? [...cur.points] : []
  const hit = points.findIndex((p) => Math.hypot(p[0] - start.x, p[1] - start.y) * d.view.zoom <= 6)
  let dragging = false
  return {
    move: (ev) => {
      if (hit < 0) return
      const p = toDoc(d, canvas, ev)
      if (!dragging && Math.hypot(p.cssX - start.cssX, p.cssY - start.cssY) < 3) return
      dragging = true
      points[hit] = [p.x, p.y, points[hit]![2]]
      store.set({ pathPreview: actions.curvatureSubpaths(points, false) })
    },
    up: () => {
      const now = performance.now()
      if (dragging) {
        lastClick = null
        actions.curvatureCommit(points, false, 'Drag Anchor Point')
        return
      }
      if (hit === 0 && points.length >= 3 && !(lastClick && lastClick.index === 0 && now - lastClick.at < DOUBLE_MS)) {
        lastClick = null
        actions.curvatureCommit(points, true, 'Close Path')
        return
      }
      if (hit >= 0) {
        if (lastClick && lastClick.index === hit && now - lastClick.at < DOUBLE_MS) {
          points[hit] = [points[hit]![0], points[hit]![1], !points[hit]![2]]
          lastClick = null
          actions.curvatureCommit(points, false, points[hit]![2] ? 'Corner Point' : 'Smooth Point')
        } else lastClick = { index: hit, at: now }
        return
      }
      points.push([start.x, start.y, false])
      lastClick = { index: points.length - 1, at: now }
      actions.curvatureCommit(points, false, 'Add Anchor Point')
    },
  }
}


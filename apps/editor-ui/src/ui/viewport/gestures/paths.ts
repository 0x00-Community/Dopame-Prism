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
import { store } from '../../../state/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function pathSelect(ctx: GestureContext): Gesture | null {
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
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      preview = edit!(p.x - start.x, p.y - start.y, ev.altKey)
      actions.previewPath(id, preview, label)
    },
    up: () => {
      store.set({ pathPreview: null })
      if (preview) actions.editPath(id, preview, label)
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
  let preview: typeof base | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      if (Math.hypot(p.cssX - start.cssX, p.cssY - start.cssY) < 3) return
      preview = handle ? moveHandle(base, ref, handle, p.x, p.y, true) : convertAnchor(base, ref, { x: p.x, y: p.y })
      actions.previewPath(id, preview, handle ? 'Drag Handle' : 'Convert Point')
    },
    up: () => {
      store.set({ pathPreview: null })
      actions.editPath(id, preview ?? convertAnchor(base, ref, null), handle ? 'Drag Handle' : 'Convert Point')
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

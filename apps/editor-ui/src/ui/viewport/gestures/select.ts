import * as actions from '../../../actions/index.ts'
import { snapValue } from '../../../actions/guides.ts'
import { store } from '../../../state/store.ts'
import { modeOf, samplesOf, toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'
import { px, showHud, signedPx } from '../../overlays/hud.tsx'
import { edgesReady, liveWire, loadEdges, pathLength, snapToEdge } from '../../../session/magnetic.ts'

function moveSelection(ctx: GestureContext, orClick: () => void): Gesture {
  const { d, canvas, start } = ctx
  let dx = 0
  let dy = 0
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      dx = Math.round(p.x - start.x)
      dy = Math.round(p.y - start.y)
      store.set({ draft: { kind: 'move', dx, dy } })
      showHud([`ΔX: ${signedPx(dx)}`, `ΔY: ${signedPx(dy)}`], ev)
      actions.viewport.invalidate()
    },
    up: () => {
      if (dx === 0 && dy === 0) {
        store.set({ draft: null })
        return orClick()
      }
      void actions.translateSelection(dx, dy).finally(() => {
        store.set({ draft: null })
        actions.viewport.invalidate()
      })
    },
  }
}

export function patchTool(ctx: GestureContext, drop: (dx: number, dy: number) => void = actions.patchSelection): Gesture | null {
  const { e, d, canvas, start } = ctx
  if (modeOf(e) !== 'replace' || !d.selected(start.x, start.y)) return marquee({ ...ctx, active: 'lasso' })
  let dx = 0
  let dy = 0
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      dx = Math.round(p.x - start.x)
      dy = Math.round(p.y - start.y)
      store.set({ draft: { kind: 'move', dx, dy } })
      showHud([`ΔX: ${signedPx(dx)}`, `ΔY: ${signedPx(dy)}`], ev)
      actions.viewport.invalidate()
    },
    up: () => {
      store.set({ draft: null })
      actions.viewport.invalidate()
      drop(dx, dy)
    },
  }
}

export function marquee(ctx: GestureContext): Gesture | null {
  const { e, d, canvas, active, start } = ctx
  const mode = modeOf(e)
  if (mode === 'replace' && d.selected(start.x, start.y)) return moveSelection(ctx, () => actions.deselect())
  const abandon = () => {
    store.set({ draft: null })
    if (mode === 'replace') actions.deselect()
  }
  if (active === 'lasso') {
    const points = [start.x, start.y]
    store.set({ draft: { kind: 'lasso', points, cursor: null, mode } })
    return {
      move: (ev) => {
        for (const s of samplesOf(ev)) {
          const p = toDoc(d, canvas, s)
          const lx = points[points.length - 2]!
          const ly = points[points.length - 1]!
          if (Math.hypot(p.x - lx, p.y - ly) * d.view.zoom >= 1) points.push(p.x, p.y)
        }
        store.set({ draft: { kind: 'lasso', points, cursor: null, mode } })
      },
      up: () => {
        if (points.length < 6) return abandon()
        void actions.selectShape('Lasso', { kind: 'polygon', points }, mode).finally(() => store.set({ draft: null }))
      },
    }
  }
  const kind = active === 'marquee' ? 'rect' : 'ellipse'
  const round = (v: number) => (kind === 'rect' ? Math.round(v) : v)
  const snapX = (v: number) => round(snapValue(d, 'x', v))
  const snapY = (v: number) => round(snapValue(d, 'y', v))
  const sx = snapX(start.x)
  const sy = snapY(start.y)
  let box: { x: number; y: number; w: number; h: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      let dx = snapX(p.x) - sx
      let dy = snapY(p.y) - sy
      const style = store.state.select
      if (style.style === 'size') {
        dx = style.styleW
        dy = style.styleH
      } else if (style.style === 'ratio' && style.styleW > 0 && style.styleH > 0) {
        const r = style.styleW / style.styleH
        if (Math.abs(dx) / Math.max(1e-6, Math.abs(dy)) > r) dy = Math.sign(dy || 1) * Math.abs(dx) / r
        else dx = Math.sign(dx || 1) * Math.abs(dy) * r
        dx = round(dx)
        dy = round(dy)
      }
      if (ev.shiftKey && !e.shiftKey && style.style === 'normal') {
        const side = Math.max(Math.abs(dx), Math.abs(dy))
        dx = Math.sign(dx || 1) * side
        dy = Math.sign(dy || 1) * side
      }
      const fromCentre = ev.altKey && !e.altKey
      const x0 = fromCentre ? sx - dx : sx
      const y0 = fromCentre ? sy - dy : sy
      box = { x: Math.min(x0, sx + dx), y: Math.min(y0, sy + dy), w: Math.abs(sx + dx - x0), h: Math.abs(sy + dy - y0) }
      store.set({ draft: { kind, ...box } })
      showHud([`W: ${px(box.w)}`, `H: ${px(box.h)}`], ev)
    },
    up: () => {
      const fixed = store.state.select
      const b = box ?? (fixed.style === 'size' ? { x: sx, y: sy, w: fixed.styleW, h: fixed.styleH } : null)
      if (!b || b.w < 1 || b.h < 1) return abandon()
      void actions.selectShape(kind === 'rect' ? 'Rectangular Marquee' : 'Elliptical Marquee', { kind, ...b }, mode).finally(() => store.set({ draft: null }))
    },
  }
}

export function singleLine(ctx: GestureContext, row: boolean): Gesture | null {
  const { e, d, start } = ctx
  const mode = modeOf(e)
  const { width, height } = d.snapshot
  const shape = row
    ? { kind: 'rect' as const, x: 0, y: Math.floor(start.y), w: width, h: 1 }
    : { kind: 'rect' as const, x: Math.floor(start.x), y: 0, w: 1, h: height }
  if (shape.x < 0 || shape.y < 0 || shape.x >= width || shape.y >= height) return null
  void actions.selectShape(row ? 'Single Row Marquee' : 'Single Column Marquee', shape, mode)
  return null
}

export function freeformPen(ctx: GestureContext): Gesture | null {
  const { d, canvas, start } = ctx
  const points = [start.x, start.y]
  store.set({ draft: { kind: 'lasso', points, cursor: null, mode: 'replace' } })
  return {
    move: (ev) => {
      for (const s of samplesOf(ev)) {
        const p = toDoc(d, canvas, s)
        const lx = points[points.length - 2]!
        const ly = points[points.length - 1]!
        if (Math.hypot(p.x - lx, p.y - ly) * d.view.zoom >= 1) points.push(p.x, p.y)
      }
      store.set({ draft: { kind: 'lasso', points, cursor: null, mode: 'replace' } })
    },
    up: () => {
      store.set({ draft: null })
      const closed = points.length >= 8 && Math.hypot(points[0]! - points[points.length - 2]!, points[1]! - points[points.length - 1]!) * d.view.zoom <= 8
      actions.freeformPath(closed ? points.slice(0, -2) : points, closed, 2 / d.view.zoom)
    },
  }
}

export function magneticLasso(ctx: GestureContext): Gesture | null {
  const { e, d, start, lastDown } = ctx
  const draft = store.state.draft
  const now = performance.now()
  const last = lastDown.current
  const double = now - last.t < 350 && Math.hypot(e.clientX - last.x, e.clientY - last.y) < 5
  lastDown.current = { x: e.clientX, y: e.clientY, t: now }
  if (draft?.kind === 'polygon' && draft.magnetic) {
    const near = Math.hypot((draft.points[0]! - start.x) * d.view.zoom, (draft.points[1]! - start.y) * d.view.zoom) <= 8
    if ((near && draft.points.length >= 6) || double) return actions.finishPolygon(), null
    store.set({ draft: { ...draft, points: [...draft.points, ...(draft.live ?? [start.x, start.y])], live: [] } })
    return null
  }
  const mode = modeOf(e)
  const begin = () => {
    const { contrast, width } = store.state.magnetic
    void loadEdges(d, contrast).then(() => {
      const [x, y] = snapToEdge(start.x, start.y, width, contrast)
      const current = store.state.draft
      if (current?.kind === 'polygon' && current.magnetic && current.points.length === 2) store.set({ draft: { ...current, points: [x, y] } })
    })
    store.set({ draft: { kind: 'polygon', points: [start.x, start.y], cursor: [start.x, start.y], mode, magnetic: true, live: [] } })
  }
  if (mode === 'replace' && d.selected(start.x, start.y)) return moveSelection(ctx, begin)
  begin()
  return null
}

export function trackMagnetic(x: number, y: number): void {
  const draft = store.state.draft
  if (draft?.kind !== 'polygon' || !draft.magnetic || !store.doc || !edgesReady(store.doc.id)) return
  const { width, contrast, frequency } = store.state.magnetic
  const [tx, ty] = snapToEdge(x, y, width, contrast)
  let points = draft.points
  let lx = points[points.length - 2]!
  let ly = points[points.length - 1]!
  let live = liveWire(lx, ly, tx, ty, width * 2)
  const spacing = 10 + (100 - frequency) * 2
  while (pathLength(live, lx, ly) > spacing && live.length > 8) {
    const cut = Math.max(2, Math.floor((live.length / 2) * 0.6) * 2)
    points = [...points, ...live.slice(0, cut)]
    lx = points[points.length - 2]!
    ly = points[points.length - 1]!
    live = liveWire(lx, ly, tx, ty, width * 2)
  }
  store.set({ draft: { ...draft, points, live, cursor: [x, y] } })
}

export function polygon(ctx: GestureContext): Gesture | null {
  const { e, d, start, lastDown } = ctx
  const draft = store.state.draft
  const now = performance.now()
  const last = lastDown.current
  const double = now - last.t < 350 && Math.hypot(e.clientX - last.x, e.clientY - last.y) < 5
  lastDown.current = { x: e.clientX, y: e.clientY, t: now }
  if (draft?.kind === 'polygon') {
    const near = Math.hypot((draft.points[0]! - start.x) * d.view.zoom, (draft.points[1]! - start.y) * d.view.zoom) <= 8
    if ((near && draft.points.length >= 6) || double) actions.finishPolygon()
    else store.set({ draft: { ...draft, points: [...draft.points, start.x, start.y] } })
  } else {
    const mode = modeOf(e)
    const begin = () => store.set({ draft: { kind: 'polygon', points: [start.x, start.y], cursor: [start.x, start.y], mode } })
    if (mode === 'replace' && d.selected(start.x, start.y)) return moveSelection(ctx, begin)
    begin()
  }
  return null
}

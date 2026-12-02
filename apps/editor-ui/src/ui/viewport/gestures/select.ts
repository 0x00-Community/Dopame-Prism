import * as actions from '../../../actions/index.ts'
import { viewport } from '../../../platform/viewport.ts'
import { snapValue } from '../../../actions/index.ts'
import { store, type SelectionMode } from '../../../state/store.ts'
import type { SelectionShape } from '../../../model/ops.ts'
import { modeOf, samplesOf, toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'
import { px, showHud, signedPx } from '../../overlays/hud.tsx'
import { edgeSnap, edgeTrace, onEdgesArrive, prefetchEdges } from '../../../session/magnetic.ts'
import { polylineLength } from '../../../model/liveWire.ts'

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
      viewport.invalidate()
    },
    up: () => {
      if (dx === 0 && dy === 0) {
        store.set({ draft: null })
        return orClick()
      }
      void actions.translateSelection(dx, dy).finally(() => {
        store.set({ draft: null })
        viewport.invalidate()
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
      viewport.invalidate()
    },
    up: () => {
      store.set({ draft: null })
      viewport.invalidate()
      drop(dx, dy)
    },
  }
}

type ShapeFinish = (shape: SelectionShape, mode: SelectionMode) => Promise<unknown>

export function objectSelection(ctx: GestureContext): Gesture | null {
  const lasso = store.state.objectSel.mode === 'lasso'
  return marquee({ ...ctx, active: lasso ? 'lasso' : 'marquee' }, (shape, mode) => actions.selectObject(shape, mode))
}

export function marquee(ctx: GestureContext, finish?: ShapeFinish): Gesture | null {
  const { e, d, canvas, active, start } = ctx
  const mode = modeOf(e)
  if (!finish && mode === 'replace' && d.selected(start.x, start.y)) return moveSelection(ctx, () => actions.deselect())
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
        const shape = { kind: 'polygon' as const, points }
        void (finish ? finish(shape, mode) : actions.selectShape('Lasso', shape, mode)).finally(() => store.set({ draft: null }))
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
      const style = finish ? { ...store.state.select, style: 'normal' as const } : store.state.select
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
      const b = box ?? (!finish && fixed.style === 'size' ? { x: sx, y: sy, w: fixed.styleW, h: fixed.styleH } : null)
      if (!b || b.w < 1 || b.h < 1) return abandon()
      if (finish) {
        void finish({ kind: 'rect', ...b }, mode).finally(() => store.set({ draft: null }))
        return
      }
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

let guide: number[] = []
let lastCursor: [number, number] | null = null
let startPending = false

function around(x: number, y: number, r: number): { x: number; y: number; w: number; h: number } {
  return { x: Math.floor(x - r), y: Math.floor(y - r), w: Math.ceil(2 * r) + 1, h: Math.ceil(2 * r) + 1 }
}

function retrack(): void {
  const draft = store.state.draft
  const doc = store.doc
  if (draft?.kind !== 'polygon' || !draft.magnetic || !doc) return
  if (startPending && draft.points.length === 2) {
    const { width, contrast } = store.state.magnetic
    const [x, y] = edgeSnap(doc, [draft.points[0]!, draft.points[1]!], width, contrast)
    store.set({ draft: { ...draft, points: [x, y] } })
  }
  if (lastCursor) trackMagnetic(lastCursor[0], lastCursor[1])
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
    const live = draft.live && draft.live.length > 0 ? draft.live : [start.x, start.y]
    store.set({ draft: { ...draft, points: [...draft.points, ...live], live: [] } })
    guide = []
    startPending = false
    if ((near && draft.points.length >= 6) || double) {
      onEdgesArrive(null)
      actions.finishPolygon()
    }
    return null
  }
  const mode = modeOf(e)
  const begin = () => {
    const { contrast, width } = store.state.magnetic
    prefetchEdges(d, around(start.x, start.y, width + TILE_REACH), true)
    guide = []
    lastCursor = null
    const [x, y] = edgeSnap(d, [start.x, start.y], width, contrast)
    startPending = x === start.x && y === start.y
    onEdgesArrive(retrack)
    store.set({ draft: { kind: 'polygon', points: [x, y], cursor: [start.x, start.y], mode, magnetic: true, live: [] } })
  }
  if (mode === 'replace' && d.selected(start.x, start.y)) return moveSelection(ctx, begin)
  begin()
  return null
}

const TILE_REACH = 256
const MAX_FASTEN = 8

function cutAt(p: readonly number[], length: number): { head: number[]; at: [number, number] } {
  let acc = 0
  for (let k = 2; k + 1 < p.length; k += 2) {
    const seg = Math.hypot(p[k]! - p[k - 2]!, p[k + 1]! - p[k - 1]!)
    if (acc + seg >= length && seg > 0) {
      const t = (length - acc) / seg
      const at: [number, number] = [p[k - 2]! + (p[k]! - p[k - 2]!) * t, p[k - 1]! + (p[k + 1]! - p[k - 1]!) * t]
      return { head: p.slice(2, k), at }
    }
    acc += seg
  }
  return { head: p.slice(2, p.length - 2), at: [p[p.length - 2]!, p[p.length - 1]!] }
}

function trimGuide(g: readonly number[], at: readonly [number, number]): number[] {
  let best = -1
  let bestD = Infinity
  for (let k = 0; k + 1 < g.length; k += 2) {
    const dd = Math.hypot(g[k]! - at[0], g[k + 1]! - at[1])
    if (dd < bestD) {
      bestD = dd
      best = k
    }
  }
  return best < 0 ? [] : g.slice(best + 2)
}

export function trackMagnetic(x: number, y: number): void {
  const draft = store.state.draft
  const doc = store.doc
  if (draft?.kind !== 'polygon' || !draft.magnetic || !doc) return
  lastCursor = [x, y]
  const gx = guide[guide.length - 2]
  const gy = guide[guide.length - 1]
  if (gx === undefined || gy === undefined || Math.hypot(x - gx, y - gy) >= 1) guide.push(x, y)
  const { width, contrast, frequency } = store.state.magnetic
  let points = draft.points
  let ax = points[points.length - 2]!
  let ay = points[points.length - 1]!
  let bx0 = Math.min(ax, x)
  let by0 = Math.min(ay, y)
  let bx1 = Math.max(ax, x)
  let by1 = Math.max(ay, y)
  for (let k = 0; k + 1 < guide.length; k += 2) {
    bx0 = Math.min(bx0, guide[k]!)
    by0 = Math.min(by0, guide[k + 1]!)
    bx1 = Math.max(bx1, guide[k]!)
    by1 = Math.max(by1, guide[k + 1]!)
  }
  const pad = width + 64
  prefetchEdges(doc, { x: Math.floor(bx0 - pad), y: Math.floor(by0 - pad), w: Math.ceil(bx1 - bx0 + 2 * pad), h: Math.ceil(by1 - by0 + 2 * pad) })
  prefetchEdges(doc, around(x, y, width + TILE_REACH), true)
  const spacing = 10 + (100 - frequency) * 2
  let wire = edgeTrace(doc, [ax, ay], [x, y], guide, width, contrast)
  for (let n = 0; n < MAX_FASTEN && wire.complete && polylineLength(wire.points) > spacing * 1.5; n++) {
    const { head, at } = cutAt(wire.points, spacing)
    points = [...points, ...head, at[0], at[1]]
    guide = trimGuide(guide, at)
    ax = at[0]
    ay = at[1]
    wire = edgeTrace(doc, [ax, ay], [x, y], guide, width, contrast)
  }
  store.set({ draft: { ...draft, points, live: wire.points.slice(2), cursor: [x, y] } })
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

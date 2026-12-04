import type { PathAnchor, Subpath } from '../wire/snapshot.ts'
import type { ShapeSpecWire } from '../wire/layer.ts'
import type { TextPath } from '../wire/text.ts'

export interface Polyline {
  readonly x: readonly number[]
  readonly y: readonly number[]
  readonly s: readonly number[]
  readonly closed: boolean
  readonly length: number
}

export interface PathPoint {
  readonly x: number
  readonly y: number
  readonly angle: number
}

export interface Projection extends PathPoint {
  readonly s: number
  readonly d: number
  readonly side: number
}

export type TypePathHit = { readonly mode: 'on'; readonly subpath: Subpath; readonly s: number } | { readonly mode: 'in'; readonly subpaths: readonly Subpath[] }

export type MarkerKind = 'start' | 'end'

const KAPPA = 0.5522847498307936

function cubicSteps(x0: number, y0: number, x1: number, y1: number, x2: number, y2: number, x3: number, y3: number): number {
  if (x1 === x0 && y1 === y0 && x2 === x3 && y2 === y3) return 1
  const poly = Math.hypot(x1 - x0, y1 - y0) + Math.hypot(x2 - x1, y2 - y1) + Math.hypot(x3 - x2, y3 - y2)
  if (!Number.isFinite(poly)) return 1
  return Math.min(1024, Math.max(4, Math.ceil(poly)))
}

export function flattenSubpath(sp: Subpath): Polyline {
  const x: number[] = []
  const y: number[] = []
  const s: number[] = []
  const push = (px: number, py: number) => {
    if (x.length > 0) {
      const d = Math.hypot(px - x[x.length - 1]!, py - y[y.length - 1]!)
      if (d <= 1e-9) return
      s.push(s[s.length - 1]! + d)
    } else s.push(0)
    x.push(px)
    y.push(py)
  }
  const cubic = (a: PathAnchor, b: PathAnchor) => {
    const n = cubicSteps(a[0], a[1], a[4], a[5], b[2], b[3], b[0], b[1])
    for (let i = 1; i <= n; i++) {
      const t = i / n
      const u = 1 - t
      const w0 = u * u * u
      const w1 = 3 * u * u * t
      const w2 = 3 * u * t * t
      const w3 = t * t * t
      push(w0 * a[0] + w1 * a[4] + w2 * b[2] + w3 * b[0], w0 * a[1] + w1 * a[5] + w2 * b[3] + w3 * b[1])
    }
  }
  const a = sp.anchors
  if (a.length > 0) push(a[0]![0], a[0]![1])
  for (let i = 1; i < a.length; i++) cubic(a[i - 1]!, a[i]!)
  if (sp.closed && a.length > 1) cubic(a[a.length - 1]!, a[0]!)
  return { x, y, s, closed: sp.closed, length: s.length ? s[s.length - 1]! : 0 }
}

function wrap(v: number, length: number): number {
  if (length <= 0) return 0
  const r = v % length
  return r < 0 ? r + length : r
}

export function sampleAt(p: Polyline, at: number): PathPoint {
  const n = p.x.length
  if (n === 0) return { x: 0, y: 0, angle: 0 }
  if (n === 1) return { x: p.x[0]!, y: p.y[0]!, angle: 0 }
  const s = p.closed ? wrap(at, p.length) : at
  let k = 0
  if (s >= p.length) k = n - 2
  else if (s > 0) {
    let lo = 0
    let hi = n - 1
    while (hi - lo > 1) {
      const mid = (lo + hi) >> 1
      if (p.s[mid]! <= s) lo = mid
      else hi = mid
    }
    k = lo
  }
  const dx = p.x[k + 1]! - p.x[k]!
  const dy = p.y[k + 1]! - p.y[k]!
  const seg = p.s[k + 1]! - p.s[k]!
  const t = seg > 0 ? (s - p.s[k]!) / seg : 0
  return { x: p.x[k]! + dx * t, y: p.y[k]! + dy * t, angle: Math.atan2(dy, dx) }
}

export function project(p: Polyline, px: number, py: number): Projection | null {
  const n = p.x.length
  if (n < 2) return null
  let best: Projection | null = null
  for (let k = 0; k + 1 < n; k++) {
    const ax = p.x[k]!
    const ay = p.y[k]!
    const dx = p.x[k + 1]! - ax
    const dy = p.y[k + 1]! - ay
    const len2 = dx * dx + dy * dy
    const t = len2 > 0 ? Math.max(0, Math.min(1, ((px - ax) * dx + (py - ay) * dy) / len2)) : 0
    const x = ax + dx * t
    const y = ay + dy * t
    const d = Math.hypot(px - x, py - y)
    if (best && d >= best.d) continue
    const len = Math.sqrt(len2) || 1
    best = { x, y, d, s: p.s[k]! + (p.s[k + 1]! - p.s[k]!) * t, angle: Math.atan2(dy, dx), side: (dx * (py - y) - dy * (px - x)) / len }
  }
  return best
}

function insideRing(p: Polyline, x: number, y: number): boolean {
  let hit = false
  const n = p.x.length
  for (let i = 0, j = n - 1; i < n; j = i++) {
    const yi = p.y[i]!
    const yj = p.y[j]!
    if (yi > y !== yj > y && x < ((p.x[j]! - p.x[i]!) * (y - yi)) / (yj - yi) + p.x[i]!) hit = !hit
  }
  return hit
}

export function insideSubpaths(subpaths: readonly Subpath[], x: number, y: number): boolean {
  let hit = false
  for (const sp of subpaths) if (sp.closed && sp.anchors.length > 1 && insideRing(flattenSubpath(sp), x, y)) hit = !hit
  return hit
}

export function typePathTarget(groups: readonly (readonly Subpath[])[], x: number, y: number, tol: number, allowIn: boolean): TypePathHit | null {
  let near: { subpath: Subpath; s: number; d: number } | null = null
  for (const group of groups) {
    for (const sp of group) {
      if (sp.anchors.length < 2) continue
      const hit = project(flattenSubpath(sp), x, y)
      if (hit && hit.d <= tol && (!near || hit.d < near.d)) near = { subpath: sp, s: hit.s, d: hit.d }
    }
  }
  if (near) return { mode: 'on', subpath: near.subpath, s: near.s }
  if (!allowIn) return null
  for (let g = groups.length - 1; g >= 0; g--) {
    const closed = groups[g]!.filter((sp) => sp.closed && sp.anchors.length > 1)
    if (closed.length > 0 && insideSubpaths(closed, x, y)) return { mode: 'in', subpaths: closed }
  }
  return null
}

export function textPathSpan(path: TextPath, p: Polyline): { readonly from: number; readonly to: number } {
  const L = p.length
  const start = path.start ?? 0
  if (L <= 0) return { from: 0, to: 0 }
  if (p.closed) {
    let span = L
    if (path.end !== undefined) {
      span = wrap(path.end - start, L)
      if (span <= 1e-9) span += L
    }
    const from = wrap(start, L)
    return { from, to: from + span }
  }
  const from = Math.max(0, Math.min(L, start))
  return { from, to: Math.max(from, Math.min(L, path.end ?? L)) }
}

export function markerAt(path: TextPath, which: MarkerKind): PathPoint | null {
  const sp = path.subpaths[0]
  if (path.mode !== 'on' || !sp) return null
  const p = flattenSubpath(sp)
  const span = textPathSpan(path, p)
  return sampleAt(p, which === 'start' ? span.from : span.to)
}

export function hitMarker(path: TextPath, x: number, y: number, tol: number): MarkerKind | null {
  let best: MarkerKind | null = null
  let bestD = tol
  for (const which of ['end', 'start'] as const) {
    const m = markerAt(path, which)
    const d = m ? Math.hypot(m.x - x, m.y - y) : Infinity
    if (d <= bestD) {
      bestD = d
      best = which
    }
  }
  return best
}

export function dragMarker(path: TextPath, which: MarkerKind, x: number, y: number, flipBand: number): TextPath {
  const sp = path.subpaths[0]
  if (path.mode !== 'on' || !sp) return path
  const p = flattenSubpath(sp)
  const hit = project(p, x, y)
  if (!hit) return path
  const flip = hit.side > flipBand ? true : hit.side < -flipBand ? false : !!path.flip
  const s = Math.round(hit.s * 100) / 100
  const span = textPathSpan(path, p)
  const next: { -readonly [K in keyof TextPath]: TextPath[K] } = { ...path, flip }
  if (p.closed) {
    if (which === 'start') {
      next.start = s
      if (path.end === undefined) delete next.end
    } else next.end = s
    return next
  }
  if (which === 'start') next.start = Math.min(s, span.to)
  else next.end = Math.max(s, span.from)
  return next
}

function line(points: readonly (readonly [number, number])[], closed: boolean): Subpath {
  return { closed, anchors: points.map(([x, y]) => [x, y, x, y, x, y] as PathAnchor) }
}

function ellipse(cx: number, cy: number, rx: number, ry: number): Subpath {
  const kx = rx * KAPPA
  const ky = ry * KAPPA
  return {
    closed: true,
    anchors: [
      [cx + rx, cy, cx + rx, cy - ky, cx + rx, cy + ky],
      [cx, cy + ry, cx + kx, cy + ry, cx - kx, cy + ry],
      [cx - rx, cy, cx - rx, cy + ky, cx - rx, cy - ky],
      [cx, cy - ry, cx - kx, cy - ry, cx + kx, cy - ry],
    ],
  }
}

function roundedRect(x: number, y: number, w: number, h: number, radius: number): Subpath {
  const r = Math.min(radius, w / 2, h / 2)
  if (r <= 0) return line([[x, y], [x + w, y], [x + w, y + h], [x, y + h]], true)
  const k = r * KAPPA
  return {
    closed: true,
    anchors: [
      [x + r, y, x + r - k, y, x + r, y],
      [x + w - r, y, x + w - r, y, x + w - r + k, y],
      [x + w, y + r, x + w, y + r - k, x + w, y + r],
      [x + w, y + h - r, x + w, y + h - r, x + w, y + h - r + k],
      [x + w - r, y + h, x + w - r + k, y + h, x + w - r, y + h],
      [x + r, y + h, x + r, y + h, x + r - k, y + h],
      [x, y + h - r, x, y + h - r + k, x, y + h - r],
      [x, y + r, x, y + r, x, y + r - k],
    ],
  }
}

function rotated(sp: Subpath, cx: number, cy: number, degrees: number): Subpath {
  if (!degrees) return sp
  const c = Math.cos((degrees * Math.PI) / 180)
  const s = Math.sin((degrees * Math.PI) / 180)
  const turn = (px: number, py: number) => [cx + (px - cx) * c - (py - cy) * s, cy + (px - cx) * s + (py - cy) * c] as const
  return {
    closed: sp.closed,
    anchors: sp.anchors.map((a) => {
      const [x, y] = turn(a[0], a[1])
      const [ix, iy] = turn(a[2], a[3])
      const [ox, oy] = turn(a[4], a[5])
      return [x, y, ix, iy, ox, oy] as PathAnchor
    }),
  }
}

export function shapeSubpaths(shape: ShapeSpecWire): Subpath[] {
  const { x, y, w, h } = shape
  if (shape.kind === 'line') return Math.hypot(w, h) > 0 ? [line([[x, y], [x + w, y + h]], false)] : []
  if (!(w > 0) || !(h > 0)) return []
  let sp: Subpath
  if (shape.kind === 'ellipse') sp = ellipse(x + w / 2, y + h / 2, w / 2, h / 2)
  else if (shape.kind === 'triangle') sp = line([[x + w / 2, y], [x + w, y + h], [x, y + h]], true)
  else if (shape.kind === 'polygon') {
    const n = Math.max(3, Math.min(100, Math.round(shape.sides ?? 5)))
    const star = shape.star ?? 0
    const count = star > 0 ? n * 2 : n
    const pts: [number, number][] = []
    for (let i = 0; i < count; i++) {
      const a = -Math.PI / 2 + (2 * Math.PI * i) / count
      const k = star > 0 && i % 2 === 1 ? 1 - star : 1
      pts.push([x + w / 2 + (Math.cos(a) * w * k) / 2, y + h / 2 + (Math.sin(a) * h * k) / 2])
    }
    sp = line(pts, true)
  } else sp = roundedRect(x, y, w, h, shape.kind === 'rounded_rect' ? (shape.radius ?? 0) : 0)
  return [rotated(sp, x + w / 2, y + h / 2, shape.angle ?? 0)]
}

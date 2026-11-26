// Ported from PhotoCraft crates/algo/src/magnetic.rs (e22facf45).
// Copyright (c) 2026 ArtCraft Team and the PhotoCraft contributors. MIT OR Apache-2.0; see NOTICE.

import type { Rect } from './types.ts'

export interface EdgeField {
  readonly x: number
  readonly y: number
  readonly w: number
  readonly h: number
  readonly data: Uint8Array
}

export interface WireSettings {
  readonly width: number
  readonly contrast: number
}

export type Point = readonly [number, number]

export type FieldSource = (rect: Rect) => EdgeField | null

export const NO_RIDGE = 0x80
export const PIECE = 256
export const MAX_GUIDE_LENGTH = 262_144

const W_CENTRE = 0.43
const W_STRENGTH = 0.43
const W_DIRECTION = 0.14
const W_LENGTH = 0.02
const W_GUIDE = 0.4
const NEUTRAL_DIRECTION = 2 / 3
const DIRS: readonly Point[] = [
  [1, 0],
  [1, 1],
  [0, 1],
  [-1, 1],
  [-1, 0],
  [-1, -1],
  [0, -1],
  [1, -1],
]

export function wireSettings(width: number, contrastPercent: number): WireSettings {
  const w = Number.isFinite(width) ? Math.min(256, Math.max(1, width)) : 10
  const c = Number.isFinite(contrastPercent) ? Math.min(1, Math.max(0.01, contrastPercent / 100)) : 0.1
  return { width: w, contrast: c }
}

function radius(s: WireSettings): number {
  return s.width + 1.5
}

export function strengthAt(f: EdgeField, i: number): number {
  return f.data[i * 4]! / 255
}

function signedByte(b: number): number {
  return b >= 128 ? b - 256 : b
}

export function ridgeAt(f: EdgeField, i: number): boolean {
  return f.data[i * 4 + 2] !== NO_RIDGE
}

export function tangentAt(f: EdgeField, i: number): Point {
  const a = (f.data[i * 4 + 1]! / 256) * Math.PI
  return [Math.sin(a), -Math.cos(a)]
}

export function edgePoint(f: EdgeField, i: number, contrast: number): Point {
  const x = f.x + (i % f.w)
  const y = f.y + Math.floor(i / f.w)
  if (!ridgeAt(f, i) || strengthAt(f, i) < contrast) return [x + 0.5, y + 0.5]
  return [x + 0.5 + signedByte(f.data[i * 4 + 2]!) / 254, y + 0.5 + signedByte(f.data[i * 4 + 3]!) / 254]
}

export function directionCost(tp: Point | null, tq: Point | null, dx: number, dy: number): number {
  if (!tp || !tq) return NEUTRAL_DIRECTION
  const len = dx !== 0 && dy !== 0 ? Math.SQRT2 : 1
  const lx = dx / len
  const ly = dy / len
  const dp = Math.min(1, Math.abs(tp[0] * lx + tp[1] * ly))
  const dq = Math.min(1, Math.abs(lx * tq[0] + ly * tq[1]))
  return (2 / (3 * Math.PI)) * (Math.acos(dp) + Math.acos(dq))
}

function dist2Segment(px: number, py: number, ax: number, ay: number, bx: number, by: number): number {
  const vx = bx - ax
  const vy = by - ay
  const l2 = vx * vx + vy * vy
  const t = l2 > 0 ? Math.min(1, Math.max(0, ((px - ax) * vx + (py - ay) * vy) / l2)) : 0
  const dx = px - (ax + t * vx)
  const dy = py - (ay + t * vy)
  return dx * dx + dy * dy
}

export function corridor(area: Rect, guide: readonly number[], rad: number): Float32Array {
  const near = new Float32Array(area.w * area.h).fill(Infinity)
  const r2 = rad * rad
  const pts = guide.length === 2 ? [guide[0]!, guide[1]!, guide[0]!, guide[1]!] : guide
  for (let k = 0; k + 3 < pts.length; k += 2) {
    const ax = pts[k]!
    const ay = pts[k + 1]!
    const bx = pts[k + 2]!
    const by = pts[k + 3]!
    const x0 = Math.max(area.x, Math.floor(Math.min(ax, bx) - rad))
    const y0 = Math.max(area.y, Math.floor(Math.min(ay, by) - rad))
    const x1 = Math.min(area.x + area.w, Math.ceil(Math.max(ax, bx) + rad) + 1)
    const y1 = Math.min(area.y + area.h, Math.ceil(Math.max(ay, by) + rad) + 1)
    for (let y = y0; y < y1; y++) {
      for (let x = x0; x < x1; x++) {
        const d2 = dist2Segment(x + 0.5, y + 0.5, ax, ay, bx, by)
        const i = (y - area.y) * area.w + (x - area.x)
        if (d2 <= r2 && d2 < near[i]!) near[i] = d2
      }
    }
  }
  return near
}

export function nodeCost(strength: number, onEdge: boolean, d2: number, rad2: number, contrast: number): number {
  const good = Math.min(1, Math.max(0, (strength - contrast) / Math.max(contrast, 0.02))) * (0.6 + 0.4 * Math.min(1, strength))
  const pull = Math.min(1, Math.sqrt(d2 / Math.max(1, rad2)))
  return W_CENTRE * (onEdge ? 0 : 1) + W_STRENGTH * (1 - good) + W_LENGTH + W_GUIDE * pull
}

class Heap {
  #idx: Int32Array
  #key: Float64Array
  size = 0

  constructor(capacity: number) {
    this.#idx = new Int32Array(Math.max(16, capacity))
    this.#key = new Float64Array(Math.max(16, capacity))
  }

  push(i: number, d: number): void {
    if (this.size === this.#idx.length) {
      const idx = new Int32Array(this.size * 2)
      const key = new Float64Array(this.size * 2)
      idx.set(this.#idx)
      key.set(this.#key)
      this.#idx = idx
      this.#key = key
    }
    let k = this.size++
    while (k > 0) {
      const p = (k - 1) >> 1
      if (this.#key[p]! <= d) break
      this.#idx[k] = this.#idx[p]!
      this.#key[k] = this.#key[p]!
      k = p
    }
    this.#idx[k] = i
    this.#key[k] = d
  }

  topKey(): number {
    return this.#key[0]!
  }

  pop(): number {
    const top = this.#idx[0]!
    const n = --this.size
    const item = this.#idx[n]!
    const d = this.#key[n]!
    let k = 0
    for (;;) {
      const l = 2 * k + 1
      if (l >= n) break
      const r = l + 1
      const c = r < n && this.#key[r]! < this.#key[l]! ? r : l
      if (this.#key[c]! >= d) break
      this.#idx[k] = this.#idx[c]!
      this.#key[k] = this.#key[c]!
      k = c
    }
    this.#idx[k] = item
    this.#key[k] = d
    return top
  }
}

export function search(f: EdgeField, near: Float32Array, rad2: number, start: number, goal: number, contrast: number): number[] | null {
  const n = f.w * f.h
  const node = new Float32Array(n).fill(Infinity)
  const tx = new Float32Array(n)
  const ty = new Float32Array(n)
  const tangent = new Uint8Array(n)
  for (let i = 0; i < n; i++) {
    const d2 = near[i]!
    if (!Number.isFinite(d2)) continue
    const s = strengthAt(f, i)
    node[i] = nodeCost(s, s >= contrast && ridgeAt(f, i), d2, rad2, contrast)
    if (s >= 0.5 * contrast && s > 0) {
      const t = tangentAt(f, i)
      tx[i] = t[0]
      ty[i] = t[1]
      tangent[i] = 1
    }
  }
  const dist = new Float64Array(n).fill(Infinity)
  const from = new Uint8Array(n).fill(255)
  const heap = new Heap(1024)
  dist[start] = 0
  heap.push(start, 0)
  while (heap.size > 0) {
    const d = heap.topKey()
    const i = heap.pop()
    if (d > dist[i]!) continue
    if (i === goal) break
    const x = i % f.w
    const y = (i - x) / f.w
    const tp: Point | null = tangent[i] ? [tx[i]!, ty[i]!] : null
    for (let k = 0; k < 8; k++) {
      const dir = DIRS[k]!
      const nx = x + dir[0]
      const ny = y + dir[1]
      if (nx < 0 || ny < 0 || nx >= f.w || ny >= f.h) continue
      const j = ny * f.w + nx
      const cost = node[j]!
      if (!Number.isFinite(cost)) continue
      const len = dir[0] !== 0 && dir[1] !== 0 ? Math.SQRT2 : 1
      const tq: Point | null = tangent[j] ? [tx[j]!, ty[j]!] : null
      const nd = d + cost * len + W_DIRECTION * directionCost(tp, tq, dir[0], dir[1])
      if (nd < dist[j]!) {
        dist[j] = nd
        from[j] = k
        heap.push(j, nd)
      }
    }
  }
  if (!Number.isFinite(dist[goal]!)) return null
  const cells = [goal]
  let cur = goal
  while (cur !== start && cells.length <= n) {
    const dir = DIRS[from[cur]!]
    if (!dir) return null
    const x = (cur % f.w) - dir[0]
    const y = Math.floor(cur / f.w) - dir[1]
    if (x < 0 || y < 0) return null
    cur = y * f.w + x
    cells.push(cur)
  }
  return cells.reverse()
}

export function simplify(p: readonly number[], tol: number): number[] {
  const n = p.length / 2
  if (n < 3) return [...p]
  const keep = new Uint8Array(n)
  keep[0] = 1
  keep[n - 1] = 1
  const tol2 = tol * tol
  const stack: [number, number][] = [[0, n - 1]]
  while (stack.length > 0) {
    const [a, b] = stack.pop()!
    if (b <= a + 1) continue
    let far = 0
    let at = a
    for (let k = a + 1; k < b; k++) {
      const d2 = dist2Segment(p[k * 2]!, p[k * 2 + 1]!, p[a * 2]!, p[a * 2 + 1]!, p[b * 2]!, p[b * 2 + 1]!)
      if (d2 > far) {
        far = d2
        at = k
      }
    }
    if (far > tol2) {
      keep[at] = 1
      stack.push([a, at], [at, b])
    }
  }
  const out: number[] = []
  for (let k = 0; k < n; k++) if (keep[k]) out.push(p[k * 2]!, p[k * 2 + 1]!)
  return out
}

export function polylineLength(p: readonly number[]): number {
  let len = 0
  for (let k = 2; k + 1 < p.length; k += 2) len += Math.hypot(p[k]! - p[k - 2]!, p[k + 1]! - p[k - 1]!)
  return len
}

export function split(g: readonly number[], piece: number): number[][] {
  if (g.length < 2) return []
  const out: number[][] = []
  let cur = [g[0]!, g[1]!]
  let acc = 0
  for (let k = 2; k + 1 < g.length; k += 2) {
    let ax = g[k - 2]!
    let ay = g[k - 1]!
    const bx = g[k]!
    const by = g[k + 1]!
    let seg = Math.hypot(bx - ax, by - ay)
    while (acc + seg > piece && seg > 0) {
      const t = Math.min(1, Math.max(0, (piece - acc) / seg))
      const mx = ax + (bx - ax) * t
      const my = ay + (by - ay) * t
      cur.push(mx, my)
      out.push(cur)
      cur = [mx, my]
      ax = mx
      ay = my
      seg = Math.hypot(bx - ax, by - ay)
      acc = 0
    }
    cur.push(bx, by)
    acc += seg
  }
  out.push(cur)
  return out
}

export function clampPoint(p: Point, width: number, height: number): Point | null {
  if (!Number.isFinite(p[0]) || !Number.isFinite(p[1]) || width <= 0 || height <= 0) return null
  return [Math.min(width, Math.max(0, p[0])), Math.min(height, Math.max(0, p[1]))]
}

function pixelOf(p: Point, width: number, height: number): Point {
  return [Math.min(width - 1, Math.max(0, Math.floor(p[0]))), Math.min(height - 1, Math.max(0, Math.floor(p[1])))]
}

export function snapPoint(source: FieldSource, width: number, height: number, p: Point, s: WireSettings): Point | null {
  const q = clampPoint(p, width, height)
  if (!q) return null
  const r = s.width
  const [px, py] = pixelOf(q, width, height)
  const ri = Math.ceil(r) + 1
  const x0 = Math.max(0, px - ri)
  const y0 = Math.max(0, py - ri)
  const area = { x: x0, y: y0, w: Math.min(width, px + ri + 1) - x0, h: Math.min(height, py + ri + 1) - y0 }
  const f = source(area)
  if (!f) return q
  let best = -1
  let point: Point = q
  for (let i = 0; i < f.w * f.h; i++) {
    const strength = strengthAt(f, i)
    if (strength < s.contrast || !ridgeAt(f, i)) continue
    const cx = f.x + (i % f.w) + 0.5
    const cy = f.y + Math.floor(i / f.w) + 0.5
    const d = Math.hypot(cx - q[0], cy - q[1])
    if (d > r) continue
    const score = strength * (1 - 0.25 * (d / r))
    if (score > best) {
      best = score
      point = edgePoint(f, i, s.contrast)
    }
  }
  return point
}

function tracePiece(source: FieldSource, width: number, height: number, a: Point, b: Point, guide: readonly number[], s: WireSettings): number[] | null {
  const rad = radius(s)
  const [ax, ay] = pixelOf(a, width, height)
  const [bx, by] = pixelOf(b, width, height)
  let x0 = Math.min(ax, bx)
  let y0 = Math.min(ay, by)
  let x1 = Math.max(ax, bx) + 1
  let y1 = Math.max(ay, by) + 1
  for (let k = 0; k + 1 < guide.length; k += 2) {
    const [gx, gy] = pixelOf([guide[k]!, guide[k + 1]!], width, height)
    x0 = Math.min(x0, gx)
    y0 = Math.min(y0, gy)
    x1 = Math.max(x1, gx + 1)
    y1 = Math.max(y1, gy + 1)
  }
  const pad = Math.ceil(rad) + 1
  const ix0 = Math.max(0, x0 - pad)
  const iy0 = Math.max(0, y0 - pad)
  const area = { x: ix0, y: iy0, w: Math.min(width, x1 + pad) - ix0, h: Math.min(height, y1 + pad) - iy0 }
  const f = source(area)
  if (!f) return null
  const near = corridor(area, guide, rad)
  const start = (ay - area.y) * area.w + (ax - area.x)
  const goal = (by - area.y) * area.w + (bx - area.x)
  near[start] = 0
  near[goal] = 0
  const cells = search(f, near, rad * rad, start, goal, s.contrast)
  if (!cells || cells.length < 2) return [a[0], a[1], b[0], b[1]]
  const out: number[] = []
  for (const i of cells) {
    const p = edgePoint(f, i, s.contrast)
    out.push(p[0], p[1])
  }
  out[0] = a[0]
  out[1] = a[1]
  out[out.length - 2] = b[0]
  out[out.length - 1] = b[1]
  return out
}

export interface TraceResult {
  readonly points: number[]
  readonly complete: boolean
}

export function trace(source: FieldSource, width: number, height: number, from: Point, to: Point, guide: readonly number[], s: WireSettings): TraceResult {
  const a = clampPoint(from, width, height)
  const b = clampPoint(to, width, height)
  if (!a || !b) return { points: [], complete: true }
  const g: number[] = [a[0], a[1]]
  for (let k = 0; k + 1 < guide.length; k += 2) {
    const q = clampPoint([guide[k]!, guide[k + 1]!], width, height)
    if (q) g.push(q[0], q[1])
  }
  g.push(b[0], b[1])
  const coarse = simplify(g, 0.5)
  if (polylineLength(coarse) > MAX_GUIDE_LENGTH) return { points: coarse, complete: true }
  const pieces = split(coarse, PIECE)
  const out: number[] = [a[0], a[1]]
  let cur: Point = a
  let complete = true
  for (let k = 0; k < pieces.length; k++) {
    const piece = pieces[k]!
    const end: Point = [piece[piece.length - 2]!, piece[piece.length - 1]!]
    const target = k === pieces.length - 1 ? b : (snapPoint(source, width, height, end, s) ?? b)
    const part = tracePiece(source, width, height, cur, target, piece, s)
    if (!part) {
      complete = false
      out.push(target[0], target[1])
    } else {
      for (let i = 2; i < part.length; i++) out.push(part[i]!)
    }
    cur = target
  }
  return { points: simplify(out, 0.5), complete }
}

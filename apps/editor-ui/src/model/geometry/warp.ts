import type { Rect } from '../types.ts'

export interface WarpMesh {
  readonly cols: number
  readonly rows: number
  readonly us: readonly number[]
  readonly vs: readonly number[]
  readonly points: readonly number[]
}

export type WarpSplit = 'cross' | 'vertical' | 'horizontal'

export const PATCH_MARGIN = 2

export function bern(t: number): [number, number, number, number] {
  const s = 1 - t
  return [s * s * s, 3 * t * s * s, 3 * t * t * s, t * t * t]
}

function dbern(t: number): [number, number, number, number] {
  const s = 1 - t
  return [-3 * s * s, 3 * s * s - 6 * t * s, 6 * t * s - 3 * t * t, 3 * t * t]
}

export function uniformBreaks(n: number): number[] {
  return Array.from({ length: n + 1 }, (_, k) => k / n)
}

export function stride(mesh: Pick<WarpMesh, 'cols'>): number {
  return 3 * mesh.cols + 1
}

export function nodeParam(breaks: readonly number[], index: number): number {
  const seg = Math.min(breaks.length - 2, Math.floor(index / 3))
  const a = breaks[seg]!
  return a + ((breaks[seg + 1]! - a) * (index - 3 * seg)) / 3
}

export function identityMesh(box: Rect, cols: number, rows: number, us: readonly number[] = uniformBreaks(cols), vs: readonly number[] = uniformBreaks(rows)): WarpMesh {
  const points: number[] = []
  for (let J = 0; J <= 3 * rows; J++) {
    for (let I = 0; I <= 3 * cols; I++) points.push(box.x + box.w * nodeParam(us, I), box.y + box.h * nodeParam(vs, J))
  }
  return { cols, rows, us: [...us], vs: [...vs], points }
}

export function patchControl(mesh: WarpMesh, i: number, j: number): number[] {
  const n = stride(mesh)
  const out: number[] = []
  for (let b = 0; b < 4; b++) {
    for (let a = 0; a < 4; a++) {
      const k = ((3 * j + b) * n + 3 * i + a) * 2
      out.push(mesh.points[k]!, mesh.points[k + 1]!)
    }
  }
  return out
}

export function locate(breaks: readonly number[], s: number): [number, number] {
  const n = breaks.length - 1
  let i = 0
  while (i < n - 1 && s > breaks[i + 1]!) i++
  return [i, (s - breaks[i]!) / (breaks[i + 1]! - breaks[i]!)]
}

export function meshPoint(mesh: WarpMesh, s: number, t: number): [number, number] {
  const [i, u] = locate(mesh.us, s)
  const [j, v] = locate(mesh.vs, t)
  const n = stride(mesh)
  const bu = bern(u)
  const bv = bern(v)
  let x = 0
  let y = 0
  for (let b = 0; b < 4; b++) {
    for (let a = 0; a < 4; a++) {
      const w = bu[a]! * bv[b]!
      const k = ((3 * j + b) * n + 3 * i + a) * 2
      x += w * mesh.points[k]!
      y += w * mesh.points[k + 1]!
    }
  }
  return [x, y]
}

function newton(points: readonly number[], x: number, y: number, u0: number, v0: number, eu: number, ev: number): [number, number] | null {
  let u = u0
  let v = v0
  for (let it = 0; it < 12; it++) {
    const bu = bern(u)
    const bv = bern(v)
    const du = dbern(u)
    const dv = dbern(v)
    let px = 0
    let py = 0
    let xu = 0
    let yu = 0
    let xv = 0
    let yv = 0
    for (let j = 0; j < 4; j++) {
      for (let i = 0; i < 4; i++) {
        const cx = points[(j * 4 + i) * 2]!
        const cy = points[(j * 4 + i) * 2 + 1]!
        px += bu[i]! * bv[j]! * cx
        py += bu[i]! * bv[j]! * cy
        xu += du[i]! * bv[j]! * cx
        yu += du[i]! * bv[j]! * cy
        xv += bu[i]! * dv[j]! * cx
        yv += bu[i]! * dv[j]! * cy
      }
    }
    const ex = px - x
    const ey = py - y
    if (ex * ex + ey * ey < 1e-6) return u >= -eu && u <= 1 + eu && v >= -ev && v <= 1 + ev ? [u, v] : null
    const det = xu * yv - xv * yu
    if (Math.abs(det) < 1e-12) return null
    u = Math.min(1.5, Math.max(-0.5, u - (yv * ex - xv * ey) / det))
    v = Math.min(1.5, Math.max(-0.5, v - (-yu * ex + xu * ey) / det))
  }
  return null
}

export function patchInverse(points: readonly number[], x: number, y: number, eu = 1e-4, ev = 1e-4): [number, number] | null {
  for (let k = 0; k < 10; k++) {
    const u = k === 0 ? 0.5 : (1 + 2 * ((k - 1) % 3)) / 6
    const v = k === 0 ? 0.5 : (1 + 2 * Math.floor((k - 1) / 3)) / 6
    const hit = newton(points, x, y, u, v, eu, ev)
    if (hit) return hit
  }
  return null
}

export function patchBox(points: readonly number[]): [number, number, number, number] {
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (let k = 0; k < points.length; k += 2) {
    x0 = Math.min(x0, points[k]!)
    x1 = Math.max(x1, points[k]!)
    y0 = Math.min(y0, points[k + 1]!)
    y1 = Math.max(y1, points[k + 1]!)
  }
  return [x0 - PATCH_MARGIN, y0 - PATCH_MARGIN, x1 + PATCH_MARGIN, y1 + PATCH_MARGIN]
}

export function meshInverse(mesh: WarpMesh, x: number, y: number): [number, number] | null {
  for (let j = 0; j < mesh.rows; j++) {
    for (let i = 0; i < mesh.cols; i++) {
      const pts = patchControl(mesh, i, j)
      const [x0, y0, x1, y1] = patchBox(pts)
      if (x < x0 || x > x1 || y < y0 || y > y1) continue
      const hit = patchInverse(pts, x, y)
      if (!hit) continue
      const s0 = mesh.us[i]!
      const t0 = mesh.vs[j]!
      return [s0 + hit[0] * (mesh.us[i + 1]! - s0), t0 + hit[1] * (mesh.vs[j + 1]! - t0)]
    }
  }
  return null
}

export function dragSurface(mesh: WarpMesh, s: number, t: number, dx: number, dy: number): WarpMesh {
  const [i, u] = locate(mesh.us, s)
  const [j, v] = locate(mesh.vs, t)
  const n = stride(mesh)
  const bu = bern(u)
  const bv = bern(v)
  let norm = 0
  for (let b = 0; b < 4; b++) for (let a = 0; a < 4; a++) norm += (bu[a]! * bv[b]!) ** 2
  const out = [...mesh.points]
  for (let b = 0; b < 4; b++) {
    for (let a = 0; a < 4; a++) {
      const w = (bu[a]! * bv[b]!) / norm
      const k = ((3 * j + b) * n + 3 * i + a) * 2
      out[k] = out[k]! + w * dx
      out[k + 1] = out[k + 1]! + w * dy
    }
  }
  return { ...mesh, points: out }
}

export function isAnchor(mesh: WarpMesh, index: number): boolean {
  const n = stride(mesh)
  return (index % n) % 3 === 0 && Math.floor(index / n) % 3 === 0
}

export function anchors(mesh: WarpMesh): number[] {
  const n = stride(mesh)
  const out: number[] = []
  for (let J = 0; J <= 3 * mesh.rows; J += 3) for (let I = 0; I < n; I += 3) out.push(J * n + I)
  return out
}

export function handlesOf(mesh: WarpMesh, anchor: number): number[] {
  const n = stride(mesh)
  const I = anchor % n
  const J = Math.floor(anchor / n)
  const out: number[] = []
  if (I > 0) out.push(anchor - 1)
  if (I < n - 1) out.push(anchor + 1)
  if (J > 0) out.push(anchor - n)
  if (J < 3 * mesh.rows) out.push(anchor + n)
  return out
}

export function cornerAnchors(mesh: WarpMesh): number[] {
  const n = stride(mesh)
  const last = 3 * mesh.rows * n
  return [0, n - 1, last, last + n - 1]
}

export function dragNode(mesh: WarpMesh, index: number, dx: number, dy: number): WarpMesh {
  const out = [...mesh.points]
  const move = (k: number) => {
    out[k * 2] = out[k * 2]! + dx
    out[k * 2 + 1] = out[k * 2 + 1]! + dy
  }
  move(index)
  if (isAnchor(mesh, index)) for (const h of handlesOf(mesh, index)) move(h)
  return { ...mesh, points: out }
}

export function curve(mesh: WarpMesh, fixed: 'u' | 'v', t: number, steps = 32): Array<[number, number]> {
  const out: Array<[number, number]> = []
  const per = Math.max(8, Math.ceil(steps / (fixed === 'u' ? mesh.rows : mesh.cols)))
  const total = per * (fixed === 'u' ? mesh.rows : mesh.cols)
  for (let k = 0; k <= total; k++) out.push(fixed === 'u' ? meshPoint(mesh, t, k / total) : meshPoint(mesh, k / total, t))
  return out
}

export function isIdentity(mesh: WarpMesh, box: Rect): boolean {
  const base = identityMesh(box, mesh.cols, mesh.rows, mesh.us, mesh.vs).points
  return mesh.points.every((p, k) => Math.abs(p - base[k]!) < 1e-6)
}

function splitCubic(p: readonly number[], t: number): number[] {
  const lerp = (a: number, b: number) => a + (b - a) * t
  const out: number[] = []
  for (let c = 0; c < 2; c++) {
    const [a, b, d, e] = [p[c]!, p[2 + c]!, p[4 + c]!, p[6 + c]!]
    const ab = lerp(a, b)
    const bd = lerp(b, d)
    const de = lerp(d, e)
    const abd = lerp(ab, bd)
    const bde = lerp(bd, de)
    const mid = lerp(abd, bde)
    for (const [k, v] of [a, ab, abd, mid, bde, de, e].entries()) out[k * 2 + c] = v
  }
  return out
}

function splitColumns(mesh: WarpMesh, s: number): WarpMesh {
  const [i, u] = locate(mesh.us, s)
  if (u <= 1e-3 || u >= 1 - 1e-3) return mesh
  const n = stride(mesh)
  const points: number[] = []
  for (let J = 0; J <= 3 * mesh.rows; J++) {
    const row = mesh.points.slice(J * n * 2, (J + 1) * n * 2)
    const seg = splitCubic(row.slice(3 * i * 2, (3 * i + 4) * 2), u)
    points.push(...row.slice(0, 3 * i * 2), ...seg, ...row.slice((3 * i + 4) * 2))
  }
  const us = [...mesh.us.slice(0, i + 1), s, ...mesh.us.slice(i + 1)]
  return { ...mesh, cols: mesh.cols + 1, us, points }
}

function transpose(mesh: WarpMesh): WarpMesh {
  const n = stride(mesh)
  const m = 3 * mesh.rows + 1
  const points: number[] = []
  for (let I = 0; I < n; I++) for (let J = 0; J < m; J++) points.push(mesh.points[(J * n + I) * 2]!, mesh.points[(J * n + I) * 2 + 1]!)
  return { cols: mesh.rows, rows: mesh.cols, us: mesh.vs, vs: mesh.us, points }
}

export function splitMesh(mesh: WarpMesh, kind: WarpSplit, s: number, t: number): WarpMesh {
  let out = mesh
  if (kind !== 'horizontal') out = splitColumns(out, s)
  if (kind !== 'vertical') out = transpose(splitColumns(transpose(out), t))
  return out
}

export function shownHandles(mesh: WarpMesh, selected: number | null): Array<[number, number]> {
  const owners = mesh.cols === 1 && mesh.rows === 1 ? cornerAnchors(mesh) : selected !== null && isAnchor(mesh, selected) ? [selected] : []
  return owners.flatMap((a) => handlesOf(mesh, a).map((h): [number, number] => [h, a]))
}

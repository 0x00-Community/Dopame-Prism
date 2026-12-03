import type { Rect } from '../types.ts'
import { bern, identityMesh, locate, meshPoint, uniformBreaks, type WarpMesh } from './warp.ts'
import { warpMapper, type TextWarp } from './warpStyles.ts'

export const FIT_TOLERANCE = 0.5
export const MAX_FIT_PATCHES = 32
const SEARCH_TOLERANCE = 0.8 * FIT_TOLERANCE
const SAMPLES = 8

type Mapper = (s: number, t: number) => [number, number]

function basisRow(breaks: readonly number[], s: number): Float64Array {
  const out = new Float64Array(3 * (breaks.length - 1) + 1)
  const [i, u] = locate(breaks, s)
  const b = bern(u)
  for (let k = 0; k < 4; k++) out[3 * i + k] = b[k]!
  return out
}

function samplesOf(breaks: readonly number[], per: number): number[] {
  const out: number[] = []
  for (let i = 0; i < breaks.length - 1; i++) for (let k = 0; k < per; k++) out.push(breaks[i]! + ((breaks[i + 1]! - breaks[i]!) * k) / per)
  out.push(1)
  return out
}

function solve(a: Float64Array[], b: Float64Array[]): Float64Array[] {
  const n = a.length
  const m = b[0]!.length
  const A = a.map((r) => Float64Array.from(r))
  const B = b.map((r) => Float64Array.from(r))
  for (let c = 0; c < n; c++) {
    let p = c
    for (let r = c + 1; r < n; r++) if (Math.abs(A[r]![c]!) > Math.abs(A[p]![c]!)) p = r
    ;[A[c], A[p]] = [A[p]!, A[c]!]
    ;[B[c], B[p]] = [B[p]!, B[c]!]
    const pivot = A[c]![c]!
    for (let r = 0; r < n; r++) {
      if (r === c) continue
      const f = A[r]![c]! / pivot
      if (f === 0) continue
      for (let k = c; k < n; k++) A[r]![k]! -= f * A[c]![k]!
      for (let k = 0; k < m; k++) B[r]![k]! -= f * B[c]![k]!
    }
  }
  return B.map((r, i) => r.map((v) => v / A[i]![i]!))
}

function normal(rows: readonly Float64Array[]): Float64Array[] {
  const n = rows[0]!.length
  const out = Array.from({ length: n }, () => new Float64Array(n))
  for (const r of rows) for (let i = 0; i < n; i++) if (r[i]) for (let j = 0; j < n; j++) out[i]![j]! += r[i]! * r[j]!
  return out
}

function project(rows: readonly Float64Array[], values: readonly Float64Array[]): Float64Array[] {
  const n = rows[0]!.length
  const m = values[0]!.length
  const out = Array.from({ length: n }, () => new Float64Array(m))
  rows.forEach((r, s) => {
    for (let i = 0; i < n; i++) if (r[i]) for (let k = 0; k < m; k++) out[i]![k]! += r[i]! * values[s]![k]!
  })
  return out
}

export function fitMesh(map: Mapper, cols: number, rows: number, us: readonly number[] = uniformBreaks(cols), vs: readonly number[] = uniformBreaks(rows)): { mesh: WarpMesh; error: number } {
  const su = samplesOf(us, SAMPLES)
  const sv = samplesOf(vs, SAMPLES)
  const Bu = su.map((s) => basisRow(us, s))
  const Bv = sv.map((t) => basisRow(vs, t))
  const nu = 3 * cols + 1
  const nv = 3 * rows + 1
  const values = sv.map((t) => su.map((s) => map(s, t)))
  const coeff = ([0, 1] as const).map((c) => {
    const F = sv.map((_, j) => Float64Array.from(su, (_, i) => values[j]![i]![c]))
    const Xt = solve(normal(Bu), project(Bu, transposeOf(F)))
    return solve(normal(Bv), project(Bv, transposeOf(Xt)))
  })
  const points: number[] = []
  for (let J = 0; J < nv; J++) for (let I = 0; I < nu; I++) points.push(coeff[0]![J]![I]!, coeff[1]![J]![I]!)
  const mesh: WarpMesh = { cols, rows, us: [...us], vs: [...vs], points }
  return { mesh, error: fitError(mesh, map) }
}

function transposeOf(rows: readonly Float64Array[]): Float64Array[] {
  const n = rows[0]!.length
  return Array.from({ length: n }, (_, i) => Float64Array.from(rows, (r) => r[i]!))
}

export function fitError(mesh: WarpMesh, map: Mapper, per = SAMPLES + 3): number {
  let err = 0
  for (const t of samplesOf(mesh.vs, per)) {
    for (const s of samplesOf(mesh.us, per)) {
      const [x, y] = meshPoint(mesh, s, t)
      const [mx, my] = map(s, t)
      err = Math.max(err, Math.hypot(x - mx, y - my))
    }
  }
  return err
}

export function styleMapper(style: TextWarp, box: Rect): Mapper {
  const map = warpMapper(style, box.w, box.h)
  return (s, t) => {
    const [u, v] = map(s, t)
    return [box.x + u * box.w, box.y + v * box.h]
  }
}

export function styleMesh(style: TextWarp, box: Rect, cols: number, rows: number): { mesh: WarpMesh; error: number } {
  if (style.style === 'none') return { mesh: identityMesh(box, cols, rows), error: 0 }
  const map = styleMapper(style, box)
  let best = fitMesh(map, cols, rows)
  let k = 1
  const limit = Math.floor(MAX_FIT_PATCHES / Math.max(cols, rows))
  while (best.error > SEARCH_TOLERANCE && k < limit) {
    k = Math.min(limit, Math.max(k + 1, Math.ceil(k * Math.sqrt(best.error / SEARCH_TOLERANCE))))
    const next = fitMesh(map, cols * k, rows * k)
    if (next.error < best.error) best = next
  }
  return best
}

export function regrid(mesh: WarpMesh, cols: number, rows: number): WarpMesh {
  return fitMesh((s, t) => meshPoint(mesh, s, t), cols, rows).mesh
}

export function bendHandle(mesh: WarpMesh, style: TextWarp): [number, number] {
  return style.orientation === 'vertical' ? meshPoint(mesh, 0, 0.5) : meshPoint(mesh, 0.5, 0)
}

export function bendAfterDrag(style: TextWarp, box: Rect, start: number, dx: number, dy: number): number {
  const delta = style.orientation === 'vertical' ? (-2 * dx) / Math.max(1, box.w) : (-2 * dy) / Math.max(1, box.h)
  return Math.max(-1, Math.min(1, Math.round((start + delta) * 100) / 100))
}

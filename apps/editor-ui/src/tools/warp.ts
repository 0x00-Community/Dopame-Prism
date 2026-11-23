import type { Rect } from '../core/types.ts'

export type WarpStyle = 'custom' | 'arc' | 'bulge' | 'flag'

export const WARP_STYLES: readonly { id: WarpStyle; label: string }[] = [
  { id: 'custom', label: 'Custom' },
  { id: 'arc', label: 'Arc' },
  { id: 'bulge', label: 'Bulge' },
  { id: 'flag', label: 'Flag' },
]

export const CORNERS = [0, 3, 12, 15] as const

export const TANGENTS: readonly (readonly [number, number])[] = [
  [1, 0],
  [4, 0],
  [2, 3],
  [7, 3],
  [8, 12],
  [13, 12],
  [11, 15],
  [14, 15],
]

const PEAK = 4 / 3

function bern(t: number): [number, number, number, number] {
  const s = 1 - t
  return [s * s * s, 3 * t * s * s, 3 * t * t * s, t * t * t]
}

function dbern(t: number): [number, number, number, number] {
  const s = 1 - t
  return [-3 * s * s, 3 * s * s - 6 * t * s, 6 * t * s - 3 * t * t, 3 * t * t]
}

export function warpPreset(box: Rect, style: WarpStyle, bend: number): number[] {
  const out: number[] = []
  const b = bend / 100
  for (let j = 0; j < 4; j++) {
    for (let i = 0; i < 4; i++) {
      const mid = i === 1 || i === 2 ? PEAK : 0
      let dy = 0
      if (style === 'arc') dy = -b * box.h * 0.5 * mid
      if (style === 'bulge') dy = b * box.h * 0.5 * mid * ((2 * j) / 3 - 1)
      if (style === 'flag') dy = b * box.h * 0.25 * PEAK * (i === 1 ? -1 : i === 2 ? 1 : 0)
      out.push(box.x + (box.w * i) / 3, box.y + (box.h * j) / 3 + dy)
    }
  }
  return out
}

export function warpPoint(points: readonly number[], u: number, v: number): [number, number] {
  const bu = bern(u)
  const bv = bern(v)
  let x = 0
  let y = 0
  for (let j = 0; j < 4; j++) {
    for (let i = 0; i < 4; i++) {
      const w = bu[i]! * bv[j]!
      x += w * points[(j * 4 + i) * 2]!
      y += w * points[(j * 4 + i) * 2 + 1]!
    }
  }
  return [x, y]
}

function newton(points: readonly number[], x: number, y: number, u0: number, v0: number): [number, number] | null {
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
    if (ex * ex + ey * ey < 1e-6) return u >= -1e-4 && u <= 1 + 1e-4 && v >= -1e-4 && v <= 1 + 1e-4 ? [u, v] : null
    const det = xu * yv - xv * yu
    if (Math.abs(det) < 1e-12) return null
    u = Math.min(1.5, Math.max(-0.5, u - (yv * ex - xv * ey) / det))
    v = Math.min(1.5, Math.max(-0.5, v - (-yu * ex + xu * ey) / det))
  }
  return null
}

export function warpInverse(points: readonly number[], x: number, y: number): [number, number] | null {
  for (let k = 0; k < 10; k++) {
    const u = k === 0 ? 0.5 : (1 + 2 * ((k - 1) % 3)) / 6
    const v = k === 0 ? 0.5 : (1 + 2 * Math.floor((k - 1) / 3)) / 6
    const hit = newton(points, x, y, u, v)
    if (hit) return hit
  }
  return null
}

export function dragSurface(points: readonly number[], u: number, v: number, dx: number, dy: number): number[] {
  const bu = bern(u)
  const bv = bern(v)
  let norm = 0
  for (let j = 0; j < 4; j++) for (let i = 0; i < 4; i++) norm += (bu[i]! * bv[j]!) ** 2
  const out = [...points]
  for (let j = 0; j < 4; j++) {
    for (let i = 0; i < 4; i++) {
      const w = (bu[i]! * bv[j]!) / norm
      out[(j * 4 + i) * 2] = out[(j * 4 + i) * 2]! + w * dx
      out[(j * 4 + i) * 2 + 1] = out[(j * 4 + i) * 2 + 1]! + w * dy
    }
  }
  return out
}

export function dragPoint(points: readonly number[], index: number, dx: number, dy: number): number[] {
  const out = [...points]
  const move = (k: number) => {
    out[k * 2] = out[k * 2]! + dx
    out[k * 2 + 1] = out[k * 2 + 1]! + dy
  }
  move(index)
  if ((CORNERS as readonly number[]).includes(index)) for (const [t, c] of TANGENTS) if (c === index) move(t)
  return out
}

export function curve(points: readonly number[], fixed: 'u' | 'v', t: number, steps = 32): Array<[number, number]> {
  const out: Array<[number, number]> = []
  for (let k = 0; k <= steps; k++) out.push(fixed === 'u' ? warpPoint(points, t, k / steps) : warpPoint(points, k / steps, t))
  return out
}

export function isIdentity(points: readonly number[], box: Rect): boolean {
  const base = warpPreset(box, 'custom', 0)
  return points.every((p, k) => Math.abs(p - base[k]!) < 1e-6)
}

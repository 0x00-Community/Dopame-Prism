import type { Rect } from '../core/types.ts'

export type Affine = readonly [number, number, number, number, number, number]

export const IDENTITY: Affine = [1, 0, 0, 1, 0, 0]

export function multiply(m: Affine, n: Affine): Affine {
  return [
    m[0] * n[0] + m[2] * n[1],
    m[1] * n[0] + m[3] * n[1],
    m[0] * n[2] + m[2] * n[3],
    m[1] * n[2] + m[3] * n[3],
    m[0] * n[4] + m[2] * n[5] + m[4],
    m[1] * n[4] + m[3] * n[5] + m[5],
  ]
}

export function invert(m: Affine): Affine | null {
  const det = m[0] * m[3] - m[1] * m[2]
  if (Math.abs(det) < 1e-8) return null
  const a = m[3] / det
  const b = -m[1] / det
  const c = -m[2] / det
  const d = m[0] / det
  return [a, b, c, d, -(a * m[4] + c * m[5]), -(b * m[4] + d * m[5])]
}

export function apply(m: Affine, x: number, y: number): [number, number] {
  return [m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5]]
}

export interface TransformParts {
  readonly bounds: Rect
  readonly sx: number
  readonly sy: number
  readonly angle: number
  readonly tx: number
  readonly ty: number
}

export function centre(parts: TransformParts): [number, number] {
  return [parts.bounds.x + parts.bounds.w / 2, parts.bounds.y + parts.bounds.h / 2]
}

export function forward(parts: TransformParts): Affine {
  const [cx, cy] = centre(parts)
  const cos = Math.cos(parts.angle)
  const sin = Math.sin(parts.angle)
  const toOrigin: Affine = [1, 0, 0, 1, -cx, -cy]
  const scale: Affine = [parts.sx, 0, 0, parts.sy, 0, 0]
  const rotate: Affine = [cos, sin, -sin, cos, 0, 0]
  const back: Affine = [1, 0, 0, 1, cx + parts.tx, cy + parts.ty]
  return multiply(back, multiply(rotate, multiply(scale, toOrigin)))
}

export function corners(parts: TransformParts): Array<[number, number]> {
  const m = forward(parts)
  const { x, y, w, h } = parts.bounds
  return [apply(m, x, y), apply(m, x + w, y), apply(m, x + w, y + h), apply(m, x, y + h)]
}

export type Handle = readonly [number, number]

export const HANDLES: readonly Handle[] = [
  [-1, -1],
  [0, -1],
  [1, -1],
  [1, 0],
  [1, 1],
  [0, 1],
  [-1, 1],
  [-1, 0],
]

export function handlePoint(parts: TransformParts, h: Handle): [number, number] {
  const b = parts.bounds
  return apply(forward(parts), b.x + ((h[0] + 1) / 2) * b.w, b.y + ((h[1] + 1) / 2) * b.h)
}

export function scaleBy(start: TransformParts, h: Handle, px: number, py: number, free: boolean): TransformParts {
  const [cx, cy] = centre(start)
  const cos = Math.cos(start.angle)
  const sin = Math.sin(start.angle)
  const ox = px - (cx + start.tx)
  const oy = py - (cy + start.ty)
  const qx = cos * ox + sin * oy
  const qy = -sin * ox + cos * oy
  const w = start.bounds.w
  const hgt = start.bounds.h
  const fixedX = (-h[0] * start.sx * w) / 2
  const fixedY = (-h[1] * start.sy * hgt) / 2
  let sx = h[0] !== 0 ? (qx - fixedX) / (h[0] * w) : start.sx
  let sy = h[1] !== 0 ? (qy - fixedY) / (h[1] * hgt) : start.sy
  if (!free && h[0] !== 0 && h[1] !== 0) {
    const ratio = (sx / start.sx + sy / start.sy) / 2
    sx = start.sx * ratio
    sy = start.sy * ratio
  }
  if (Math.abs(sx) < 1e-3) sx = 1e-3 * Math.sign(sx || 1)
  if (Math.abs(sy) < 1e-3) sy = 1e-3 * Math.sign(sy || 1)
  const centreQx = h[0] !== 0 ? fixedX + (h[0] * sx * w) / 2 : 0
  const centreQy = h[1] !== 0 ? fixedY + (h[1] * sy * hgt) / 2 : 0
  const worldX = cx + start.tx + cos * centreQx - sin * centreQy
  const worldY = cy + start.ty + sin * centreQx + cos * centreQy
  return { ...start, sx, sy, tx: worldX - cx, ty: worldY - cy }
}

export function inside(parts: TransformParts, px: number, py: number): boolean {
  const inv = invert(forward(parts))
  if (!inv) return false
  const [x, y] = apply(inv, px, py)
  const b = parts.bounds
  return x >= b.x && x <= b.x + b.w && y >= b.y && y <= b.y + b.h
}

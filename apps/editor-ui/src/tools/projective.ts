// Edit > Transform > Skew / Distort / Perspective: the Free Transform box as a free
// quadrilateral. The layer's bounds map onto the quad by a homography (protocol §5.5:
// layer.transform with 9 numbers, row-major); a parallelogram stays an affine matrix.

import type { Rect } from '../core/types.ts'
import type { Affine, Handle } from './affine.ts'

export type Pt = readonly [number, number]
// Corners in order: top-left, top-right, bottom-right, bottom-left.
export type Quad = readonly [Pt, Pt, Pt, Pt]
export type Homography = readonly [number, number, number, number, number, number, number, number, number]
export type QuadMode = 'skew' | 'distort' | 'perspective'

export function rectQuad(b: Rect): Quad {
  return [
    [b.x, b.y],
    [b.x + b.w, b.y],
    [b.x + b.w, b.y + b.h],
    [b.x, b.y + b.h],
  ]
}

// The homography taking `s` to `d` (8x8 Gaussian elimination with pivoting), m8 = 1.
export function homography(s: Quad, d: Quad): Homography | null {
  const a: number[][] = []
  for (let i = 0; i < 4; i++) {
    const [x, y] = s[i]!
    const [u, v] = d[i]!
    a.push([x, y, 1, 0, 0, 0, -u * x, -u * y, u])
    a.push([0, 0, 0, x, y, 1, -v * x, -v * y, v])
  }
  for (let c = 0; c < 8; c++) {
    let p = c
    for (let r = c + 1; r < 8; r++) if (Math.abs(a[r]![c]!) > Math.abs(a[p]![c]!)) p = r
    if (Math.abs(a[p]![c]!) < 1e-12) return null
    ;[a[c], a[p]] = [a[p]!, a[c]!]
    for (let r = 0; r < 8; r++) {
      if (r === c) continue
      const f = a[r]![c]! / a[c]![c]!
      for (let k = c; k < 9; k++) a[r]![k]! -= f * a[c]![k]!
    }
  }
  const h = a.map((row, i) => row[8]! / row[i]!)
  return [h[0]!, h[1]!, h[2]!, h[3]!, h[4]!, h[5]!, h[6]!, h[7]!, 1]
}

export function invert3(m: Homography): Homography | null {
  const o = [
    m[4] * m[8] - m[5] * m[7],
    m[2] * m[7] - m[1] * m[8],
    m[1] * m[5] - m[2] * m[4],
    m[5] * m[6] - m[3] * m[8],
    m[0] * m[8] - m[2] * m[6],
    m[2] * m[3] - m[0] * m[5],
    m[3] * m[7] - m[4] * m[6],
    m[1] * m[6] - m[0] * m[7],
    m[0] * m[4] - m[1] * m[3],
  ]
  const det = m[0] * o[0]! + m[1] * o[3]! + m[2] * o[6]!
  if (!Number.isFinite(det) || Math.abs(det) < 1e-12) return null
  // The exact inverse, so w > 0 still marks points in front of the horizon.
  return o.map((v) => v / det) as unknown as Homography
}

export function apply3(m: Homography, x: number, y: number): Pt {
  const w = m[6] * x + m[7] * y + m[8]
  return [(m[0] * x + m[1] * y + m[2]) / w, (m[3] * x + m[4] * y + m[5]) / w]
}

export function isAffine(m: Homography): boolean {
  return Math.abs(m[6]) < 1e-12 && Math.abs(m[7]) < 1e-12
}

// The canvas-style affine [a, b, c, d, e, f] (x' = a x + c y + e) of an affine homography.
export function toAffine(m: Homography): Affine {
  return [m[0] / m[8], m[3] / m[8], m[1] / m[8], m[4] / m[8], m[2] / m[8], m[5] / m[8]]
}

// The display's inverse: [a, b, c, d, e, f, g, h, sign] with x = (a X + c Y + e) / w,
// w = g X + h Y + 1; a point is in front of the horizon when w * sign > 0.
export function displayInverse(m: Homography): number[] | null {
  const inv = invert3(m)
  if (!inv || Math.abs(inv[8]) < 1e-12) return null
  const k = 1 / inv[8]
  return [inv[0] * k, inv[3] * k, inv[1] * k, inv[4] * k, inv[2] * k, inv[5] * k, inv[6] * k, inv[7] * k, Math.sign(inv[8])]
}

const CORNER: Record<string, number> = { '-1,-1': 0, '1,-1': 1, '1,1': 2, '-1,1': 3 }
const SIDE: Record<string, readonly [number, number]> = { '0,-1': [0, 1], '1,0': [1, 2], '0,1': [2, 3], '-1,0': [3, 0] }

export function quadHandle(q: Quad, h: Handle): Pt {
  const corner = CORNER[`${h[0]},${h[1]}`]
  if (corner !== undefined) return q[corner]!
  const [i, j] = SIDE[`${h[0]},${h[1]}`]!
  return [(q[i]![0] + q[j]![0]) / 2, (q[i]![1] + q[j]![1]) / 2]
}

export function quadCentre(q: Quad): Pt {
  return [(q[0][0] + q[1][0] + q[2][0] + q[3][0]) / 4, (q[0][1] + q[1][1] + q[2][1] + q[3][1]) / 4]
}

export function insideQuad(q: Quad, x: number, y: number): boolean {
  let inside = false
  for (let i = 0, j = 3; i < 4; j = i++) {
    const [xi, yi] = q[i]!
    const [xj, yj] = q[j]!
    if (yi > y !== yj > y && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) inside = !inside
  }
  return inside
}

export function moveQuad(q: Quad, dx: number, dy: number): Quad {
  return q.map(([x, y]) => [x + dx, y + dy] as Pt) as unknown as Quad
}

export function rotateQuad(q: Quad, angle: number): Quad {
  const [cx, cy] = quadCentre(q)
  const c = Math.cos(angle)
  const s = Math.sin(angle)
  return q.map(([x, y]) => [cx + (x - cx) * c - (y - cy) * s, cy + (x - cx) * s + (y - cy) * c] as Pt) as unknown as Quad
}

// One handle drag of (dx, dy) from the quad at the drag's start, as in Photoshop:
// Distort moves a corner freely; Perspective moves a corner and mirrors the move on
// the corner that shares its edge along the drag's main axis; Skew slides a side's two
// corners along the side (a side handle in any mode moves both its corners).
export function dragQuad(q: Quad, h: Handle, dx: number, dy: number, mode: QuadMode): Quad {
  const out = q.map((p) => [p[0], p[1]] as [number, number])
  const corner = CORNER[`${h[0]},${h[1]}`]
  if (corner === undefined) {
    const [i, j] = SIDE[`${h[0]},${h[1]}`]!
    let mx = dx
    let my = dy
    if (mode === 'skew' || mode === 'perspective') {
      // along the side only
      const ex = q[j]![0] - q[i]![0]
      const ey = q[j]![1] - q[i]![1]
      const len2 = ex * ex + ey * ey || 1
      const t = (dx * ex + dy * ey) / len2
      mx = ex * t
      my = ey * t
    }
    out[i]![0] += mx
    out[i]![1] += my
    out[j]![0] += mx
    out[j]![1] += my
    return out as unknown as Quad
  }
  if (mode === 'skew') {
    // a corner slides along its horizontal or vertical side, whichever the drag follows
    if (Math.abs(dx) >= Math.abs(dy)) out[corner]![0] += dx
    else out[corner]![1] += dy
    return out as unknown as Quad
  }
  out[corner]![0] += dx
  out[corner]![1] += dy
  if (mode === 'perspective') {
    const horizontal = Math.abs(dx) >= Math.abs(dy)
    // the corner sharing the top/bottom side (horizontal drag) or the left/right side
    const partner = horizontal ? [1, 0, 3, 2][corner]! : [3, 2, 1, 0][corner]!
    out[corner]![horizontal ? 1 : 0] = q[corner]![horizontal ? 1 : 0]
    if (horizontal) out[partner]![0] -= dx
    else out[partner]![1] -= dy
  }
  return out as unknown as Quad
}

import { homography, type Homography, type Quad } from './projective.ts'

export type Quad8 = readonly [number, number, number, number, number, number, number, number]

export interface WarpPlane {
  readonly src: Quad8
  readonly dst: Quad8
}

export const quadOf = (q: Quad8): Quad => [
  [q[0], q[1]],
  [q[2], q[3]],
  [q[4], q[5]],
  [q[6], q[7]],
]

export function rectQuad8(x: number, y: number, w: number, h: number): Quad8 {
  return [x, y, x + w, y, x + w, y + h, x, y + h]
}

function inside(q: Quad8, x: number, y: number): boolean {
  let hit = false
  for (let i = 0, j = 3; i < 4; j = i++) {
    const xi = q[2 * i]!
    const yi = q[2 * i + 1]!
    const xj = q[2 * j]!
    const yj = q[2 * j + 1]!
    if (yi > y !== yj > y && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) hit = !hit
  }
  return hit
}

function edgeDistance(q: Quad8, x: number, y: number): number {
  let best = Infinity
  for (let i = 0; i < 4; i++) {
    const ax = q[2 * i]!
    const ay = q[2 * i + 1]!
    const bx = q[(2 * i + 2) % 8]!
    const by = q[(2 * i + 3) % 8]!
    const dx = bx - ax
    const dy = by - ay
    const len = dx * dx + dy * dy
    const t = len > 0 ? Math.min(1, Math.max(0, ((x - ax) * dx + (y - ay) * dy) / len)) : 0
    best = Math.min(best, (ax + dx * t - x) ** 2 + (ay + dy * t - y) ** 2)
  }
  return best
}

function apply(h: Homography, x: number, y: number): [number, number] {
  const z = h[6] * x + h[7] * y + h[8]
  return [(h[0] * x + h[1] * y + h[2]) / z, (h[3] * x + h[4] * y + h[5]) / z]
}

export function warpMapper(planes: readonly WarpPlane[], backward: boolean): ((x: number, y: number) => [number, number]) | null {
  const maps = planes
    .map((p) => ({ quad: backward ? p.dst : p.src, h: backward ? homography(quadOf(p.dst), quadOf(p.src)) : homography(quadOf(p.src), quadOf(p.dst)) }))
    .filter((m): m is { quad: Quad8; h: Homography } => m.h !== null)
  if (!maps.length) return null
  return (x, y) => {
    let use = maps[0]!
    let near = Infinity
    for (const m of maps) {
      if (inside(m.quad, x, y)) {
        use = m
        break
      }
      const d = edgeDistance(m.quad, x, y)
      if (d < near) {
        near = d
        use = m
      }
    }
    return apply(use.h, x, y)
  }
}

export function warpField(planes: readonly WarpPlane[], width: number, height: number, maxNodes = 129): { gw: number; gh: number; d: Float32Array } | null {
  const back = warpMapper(planes, true)
  if (!back) return null
  const cell = Math.max(width, height) / (maxNodes - 1)
  const gw = Math.max(2, Math.min(maxNodes, Math.ceil(width / cell) + 1))
  const gh = Math.max(2, Math.min(maxNodes, Math.ceil(height / cell) + 1))
  const d = new Float32Array(gw * gh * 2)
  for (let j = 0; j < gh; j++) {
    const y = (j * height) / (gh - 1)
    for (let i = 0; i < gw; i++) {
      const x = (i * width) / (gw - 1)
      const [sx, sy] = back(x, y)
      const k = (j * gw + i) * 2
      d[k] = Number.isFinite(sx) ? sx - x : 0
      d[k + 1] = Number.isFinite(sy) ? sy - y : 0
    }
  }
  return { gw, gh, d }
}

export function warped(planes: readonly WarpPlane[]): boolean {
  return planes.some((p) => p.src.some((v, i) => v !== p.dst[i]))
}

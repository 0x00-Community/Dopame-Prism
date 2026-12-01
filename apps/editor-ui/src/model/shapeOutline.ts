import type { ShapeSpecWire } from './types.ts'

export function triangleOutline(x: number, y: number, w: number, h: number, radius: number, d = 0): number[] {
  const out: number[] = []
  if (!(w > 0) || !(h > 0)) return out
  const vx = [x + w / 2, x + w, x]
  const vy = [y, y + h, y + h]
  const side = Math.hypot(w / 2, h)
  const perimeter = w + 2 * side
  const ix = (w * vx[0]! + side * vx[1]! + side * vx[2]!) / perimeter
  const iy = (w * vy[0]! + side * vy[1]! + side * vy[2]!) / perimeter
  const rin = (w * h) / perimeter
  const r = Math.min(Math.max(radius, 0), rin)
  const round = r + d
  if (r > 0 && round > 0) {
    const k = (rin - r) / rin
    const nx: number[] = []
    const ny: number[] = []
    for (let i = 0; i < 3; i++) {
      const j = (i + 1) % 3
      const ex = vx[j]! - vx[i]!
      const ey = vy[j]! - vy[i]!
      const len = Math.hypot(ex, ey)
      const flip = (vx[i]! - ix) * (ey / len) + (vy[i]! - iy) * (-ex / len) < 0 ? -1 : 1
      nx.push((flip * ey) / len)
      ny.push((flip * -ex) / len)
    }
    const steps = Math.min(32, Math.max(4, Math.ceil(round / 2)))
    for (let i = 0; i < 3; i++) {
      const prev = (i + 2) % 3
      const cx = ix + (vx[i]! - ix) * k
      const cy = iy + (vy[i]! - iy) * k
      const a0 = Math.atan2(ny[prev]!, nx[prev]!)
      let sweep = Math.atan2(ny[i]!, nx[i]!) - a0
      while (sweep <= -Math.PI) sweep += 2 * Math.PI
      while (sweep > Math.PI) sweep -= 2 * Math.PI
      for (let t = 0; t <= steps; t++) {
        const a = a0 + (sweep * t) / steps
        out.push(cx + round * Math.cos(a), cy + round * Math.sin(a))
      }
    }
    return out
  }
  const k = (rin + d) / rin
  if (!(k > 0)) return out
  for (let i = 0; i < 3; i++) out.push(ix + (vx[i]! - ix) * k, iy + (vy[i]! - iy) * k)
  return out
}

export function shapeOutline(s: Pick<ShapeSpecWire, 'kind' | 'x' | 'y' | 'w' | 'h' | 'sides' | 'star' | 'weight' | 'radius'>): number[] | null {
  if (s.kind === 'triangle') return triangleOutline(s.x, s.y, s.w, s.h, s.radius ?? 0)
  if (s.kind === 'polygon') {
    const n = Math.min(100, Math.max(3, s.sides ?? 5))
    const star = s.star ?? 0
    const count = star > 0 ? n * 2 : n
    const cx = s.x + s.w / 2
    const cy = s.y + s.h / 2
    const out: number[] = []
    for (let i = 0; i < count; i++) {
      const a = -Math.PI / 2 + (2 * Math.PI * i) / count
      const k = star > 0 && i % 2 === 1 ? 1 - star : 1
      out.push(cx + (Math.cos(a) * s.w * k) / 2, cy + (Math.sin(a) * s.h * k) / 2)
    }
    return out
  }
  if (s.kind === 'line') {
    const len = Math.hypot(s.w, s.h)
    const half = (s.weight ?? 1) / 2
    const nx = len > 0 ? (-s.h / len) * half : 0
    const ny = len > 0 ? (s.w / len) * half : 0
    const ex = s.x + s.w
    const ey = s.y + s.h
    return [s.x + nx, s.y + ny, ex + nx, ey + ny, ex - nx, ey - ny, s.x - nx, s.y - ny]
  }
  return null
}

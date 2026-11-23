import type { ShapeSpecWire } from './types.ts'

export function shapeOutline(s: Pick<ShapeSpecWire, 'kind' | 'x' | 'y' | 'w' | 'h' | 'sides' | 'star' | 'weight'>): number[] | null {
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

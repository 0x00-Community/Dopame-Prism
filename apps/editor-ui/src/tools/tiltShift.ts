import type { TiltShift } from '../core/types.ts'

export type TiltPart = 'centre' | 'focus' | 'transition' | 'rotate'

export function tiltAxes(t: TiltShift): { d: [number, number]; n: [number, number] } {
  const a = (t.angle * Math.PI) / 180
  return { d: [Math.cos(a), Math.sin(a)], n: [-Math.sin(a), Math.cos(a)] }
}

export function tiltHandles(t: TiltShift, zoom: number): Record<TiltPart, [number, number]> {
  const { d, n } = tiltAxes(t)
  const knob = 70 / zoom
  return {
    centre: [t.x, t.y],
    focus: [t.x + n[0] * (t.focus / 2), t.y + n[1] * (t.focus / 2)],
    transition: [t.x + n[0] * (t.focus / 2 + t.transition), t.y + n[1] * (t.focus / 2 + t.transition)],
    rotate: [t.x + d[0] * knob, t.y + d[1] * knob],
  }
}

export function tiltHit(t: TiltShift, x: number, y: number, zoom: number): TiltPart | null {
  const h = tiltHandles(t, zoom)
  for (const part of ['rotate', 'transition', 'focus', 'centre'] as const) {
    const [hx, hy] = h[part]
    if (Math.hypot((hx - x) * zoom, (hy - y) * zoom) <= 9) return part
  }
  return null
}

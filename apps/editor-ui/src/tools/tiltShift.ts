import type { IrisBlur, TiltShift } from '../core/types.ts'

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

export type IrisPart = 'centre' | 'rx' | 'ry' | 'rotate' | 'focus'

export function irisPoint(i: IrisBlur, u: number, v: number): [number, number] {
  const a = (i.angle * Math.PI) / 180
  const c = Math.cos(a)
  const s = Math.sin(a)
  return [i.x + u * c - v * s, i.y + u * s + v * c]
}

export function irisHandles(i: IrisBlur, zoom: number): Record<IrisPart, [number, number]> {
  const k = Math.SQRT1_2 * i.focus
  return {
    centre: [i.x, i.y],
    rx: irisPoint(i, i.rx, 0),
    ry: irisPoint(i, 0, i.ry),
    rotate: irisPoint(i, i.rx + 24 / zoom, 0),
    focus: irisPoint(i, i.rx * k, -i.ry * k),
  }
}

export function irisHit(i: IrisBlur, x: number, y: number, zoom: number): IrisPart | null {
  const h = irisHandles(i, zoom)
  for (const part of ['rotate', 'rx', 'ry', 'focus', 'centre'] as const) {
    const [hx, hy] = h[part]
    if (Math.hypot((hx - x) * zoom, (hy - y) * zoom) <= 9) return part
  }
  return null
}

export function irisLocal(i: IrisBlur, x: number, y: number): [number, number] {
  const a = (i.angle * Math.PI) / 180
  const dx = x - i.x
  const dy = y - i.y
  return [dx * Math.cos(a) + dy * Math.sin(a), -dx * Math.sin(a) + dy * Math.cos(a)]
}

import type { Rect } from '../../model/types.ts'

export interface Box {
  readonly x0: number
  readonly y0: number
  readonly x1: number
  readonly y1: number
}

export function boxOf(points: ReadonlyArray<readonly [number, number]>, pad: number, w: number, h: number): Box | null {
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (const [x, y] of points) {
    x0 = Math.min(x0, x)
    y0 = Math.min(y0, y)
    x1 = Math.max(x1, x)
    y1 = Math.max(y1, y)
  }
  const box = { x0: Math.max(0, Math.floor(x0 - pad)), y0: Math.max(0, Math.floor(y0 - pad)), x1: Math.min(w, Math.ceil(x1 + pad)), y1: Math.min(h, Math.ceil(y1 + pad)) }
  return box.x1 > box.x0 && box.y1 > box.y0 ? box : null
}

export function rectCorners(r: Rect): Array<[number, number]> {
  return [
    [r.x, r.y],
    [r.x + r.w, r.y],
    [r.x, r.y + r.h],
    [r.x + r.w, r.y + r.h],
  ]
}

const area = (b: Box): number => (b.x1 - b.x0) * (b.y1 - b.y0)

const join = (a: Box, b: Box): Box => ({ x0: Math.min(a.x0, b.x0), y0: Math.min(a.y0, b.y0), x1: Math.max(a.x1, b.x1), y1: Math.max(a.y1, b.y1) })

const touches = (a: Box, b: Box): boolean => a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1

export function mergeBoxes(boxes: readonly Box[], max: number): Box[] {
  const out: Box[] = []
  for (const box of boxes) {
    let b = box
    for (let i = out.length - 1; i >= 0; i--) {
      const o = out[i]!
      if (touches(o, b) || area(join(o, b)) <= area(o) + area(b)) {
        b = join(o, b)
        out.splice(i, 1)
      }
    }
    out.push(b)
  }
  if (out.length <= max) return out
  return [out.reduce(join)]
}

export function boxesArea(boxes: readonly Box[]): number {
  return boxes.reduce((sum, b) => sum + area(b), 0)
}

export function intersectBox(a: Box, b: Box): Box | null {
  const box = { x0: Math.max(a.x0, b.x0), y0: Math.max(a.y0, b.y0), x1: Math.min(a.x1, b.x1), y1: Math.min(a.y1, b.y1) }
  return box.x1 > box.x0 && box.y1 > box.y0 ? box : null
}

export function boxMinus(outer: Box, inner: Box | null): Box[] {
  const cut = inner ? intersectBox(outer, inner) : null
  if (!cut) return [outer]
  const out: Box[] = []
  if (cut.y0 > outer.y0) out.push({ x0: outer.x0, y0: outer.y0, x1: outer.x1, y1: cut.y0 })
  if (cut.y1 < outer.y1) out.push({ x0: outer.x0, y0: cut.y1, x1: outer.x1, y1: outer.y1 })
  if (cut.x0 > outer.x0) out.push({ x0: outer.x0, y0: cut.y0, x1: cut.x0, y1: cut.y1 })
  if (cut.x1 < outer.x1) out.push({ x0: cut.x1, y0: cut.y0, x1: outer.x1, y1: cut.y1 })
  return out
}

export function centres(a: number, b: number): [number, number] {
  return [Math.ceil(a - 0.5), Math.ceil(b - 0.5)]
}

export function intersects(a: Rect, b: Rect): boolean {
  return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h
}

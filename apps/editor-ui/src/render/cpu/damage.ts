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

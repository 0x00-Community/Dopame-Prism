import { finish, type SliceSteps as Steps } from '../platform/slices.ts'

export interface HoleStroke {
  readonly size: number
  readonly dabs: readonly number[]
}

export interface Hole {
  readonly x: number
  readonly y: number
  readonly w: number
  readonly h: number
  readonly mask: Uint8Array
  readonly area: number
}

interface Box {
  x: number
  y: number
  w: number
  h: number
}

const STEP = 1 << 16
const f = Math.fround
const TENTH = f(0.1)
const FIFTH = f(0.2)

export function holeStep(zoom: number, dpr: number): number {
  const shown = zoom * dpr
  if (!(shown > 0) || shown >= 1) return 1
  return Math.min(16, 2 ** Math.floor(Math.log2(1 / shown)))
}

export function removeDilation(size: number): number {
  return Math.min(16, Math.max(2, Math.floor(f(f(size) * TENTH) + 0.5)))
}

function intersect(a: Box, b: Box): Box {
  if (a.w <= 0 || a.h <= 0 || b.w <= 0 || b.h <= 0) return { x: 0, y: 0, w: 0, h: 0 }
  const x0 = Math.max(a.x, b.x)
  const y0 = Math.max(a.y, b.y)
  const x1 = Math.min(a.x + a.w, b.x + b.w)
  const y1 = Math.min(a.y + a.h, b.y + b.h)
  return x1 <= x0 || y1 <= y0 ? { x: 0, y: 0, w: 0, h: 0 } : { x: x0, y: y0, w: x1 - x0, h: y1 - y0 }
}

function unite(a: Box, b: Box): Box {
  if (a.w <= 0 || a.h <= 0) return b.w <= 0 || b.h <= 0 ? { x: 0, y: 0, w: 0, h: 0 } : b
  if (b.w <= 0 || b.h <= 0) return a
  const x0 = Math.min(a.x, b.x)
  const y0 = Math.min(a.y, b.y)
  return { x: x0, y: y0, w: Math.max(a.x + a.w, b.x + b.w) - x0, h: Math.max(a.y + a.h, b.y + b.h) - y0 }
}

export function strokeCloses(stroke: HoleStroke): boolean {
  const d = stroke.dabs
  const count = Math.floor(d.length / 2)
  if (count < 3) return false
  let lx = f(d[0]!)
  let hx = lx
  let ly = f(d[1]!)
  let hy = ly
  for (let i = 0; i < count; i++) {
    const x = f(d[2 * i]!)
    const y = f(d[2 * i + 1]!)
    lx = Math.min(lx, x)
    hx = Math.max(hx, x)
    ly = Math.min(ly, y)
    hy = Math.max(hy, y)
  }
  const gap = f(Math.hypot(f(f(d[2 * count - 2]!) - f(d[0]!)), f(f(d[2 * count - 1]!) - f(d[1]!))))
  const size = f(stroke.size)
  return gap <= Math.max(f(2 * size), f(FIFTH * f(Math.hypot(f(hx - lx), f(hy - ly)))))
}

export function removeHole(strokes: readonly HoleStroke[], canvasW: number, canvasH: number): Hole | null {
  return finish(removeHoleSteps(strokes, canvasW, canvasH))
}

export function* removeHoleSteps(strokes: readonly HoleStroke[], canvasW: number, canvasH: number): Steps<Hole | null> {
  const segs: number[] = []
  let bounds: Box = { x: 0, y: 0, w: 0, h: 0 }
  for (const s of strokes) {
    const d = s.dabs
    const count = Math.floor(d.length / 2)
    if (count === 0) continue
    const size = f(s.size)
    const r = f(Math.max(0.5, f(size * 0.5)) + removeDilation(size))
    let lx = f(d[0]!)
    let hx = lx
    let ly = f(d[1]!)
    let hy = ly
    for (let i = 0; i < count; i++) {
      const x = f(d[2 * i]!)
      const y = f(d[2 * i + 1]!)
      const j = Math.min(i + 1, count - 1)
      segs.push(x, y, f(d[2 * j]!), f(d[2 * j + 1]!), r)
      lx = Math.min(lx, x)
      hx = Math.max(hx, x)
      ly = Math.min(ly, y)
      hy = Math.max(hy, y)
    }
    if (strokeCloses(s)) segs.push(f(d[2 * count - 2]!), f(d[2 * count - 1]!), f(d[0]!), f(d[1]!), r)
    const reach = { x: Math.floor(f(lx - r)) - 1, y: Math.floor(f(ly - r)) - 1, w: Math.ceil(f(f(hx - lx) + 2 * r)) + 3, h: Math.ceil(f(f(hy - ly) + 2 * r)) + 3 }
    bounds = unite(bounds, reach)
  }
  const box = intersect(bounds, { x: 0, y: 0, w: canvasW, h: canvasH })
  if (box.w <= 0 || box.h <= 0) return null
  const out = new Uint8Array(box.w * box.h)
  let work = 0
  for (let k = 0; k < segs.length; k += 5) {
    const x0 = segs[k]!
    const y0 = segs[k + 1]!
    const x1 = segs[k + 2]!
    const y1 = segs[k + 3]!
    const r = segs[k + 4]!
    const sb = intersect(
      {
        x: Math.floor(f(Math.min(x0, x1) - r)) - 1,
        y: Math.floor(f(Math.min(y0, y1) - r)) - 1,
        w: Math.ceil(f(Math.abs(f(x1 - x0)) + 2 * r)) + 3,
        h: Math.ceil(f(Math.abs(f(y1 - y0)) + 2 * r)) + 3,
      },
      box,
    )
    const dx = f(x1 - x0)
    const dy = f(y1 - y0)
    const len2 = f(f(dx * dx) + f(dy * dy))
    const r2 = f(r * r)
    for (let y = sb.y; y < sb.y + sb.h; y++) {
      const row = (y - box.y) * box.w - box.x
      const py = f(f(y + 0.5) - y0)
      const pyDy = f(py * dy)
      for (let x = sb.x; x < sb.x + sb.w; x++) {
        if (out[row + x] !== 0) continue
        const px = f(f(x + 0.5) - x0)
        const t = len2 > 0 ? Math.min(1, Math.max(0, f(f(f(px * dx) + pyDy) / len2))) : 0
        const ox = f(px - f(t * dx))
        const oy = f(py - f(t * dy))
        if (f(f(ox * ox) + f(oy * oy)) <= r2) out[row + x] = 255
      }
      work += sb.w
      if (work >= STEP) {
        work = 0
        yield
      }
    }
  }
  const outside = yield* floodFromBorder(out, box.w, box.h)
  let area = 0
  for (let y = 0; y < box.h; y++) {
    for (let i = y * box.w; i < (y + 1) * box.w; i++) {
      if (outside[i] === 0) out[i] = 255
      if (out[i] === 255) area++
    }
    work += box.w
    if (work >= STEP) {
      work = 0
      yield
    }
  }
  return { ...box, mask: out, area }
}

export interface HoleClip {
  readonly rect: { readonly x: number; readonly y: number; readonly w: number; readonly h: number }
  readonly bytes: Uint8Array
}

export function clipHole(hole: Hole, selection: HoleClip | null): Hole {
  return finish(clipHoleSteps(hole, selection))
}

export function* clipHoleSteps(hole: Hole, selection: HoleClip | null): Steps<Hole> {
  if (!selection) return hole
  const s = selection.rect
  const mask = new Uint8Array(hole.mask.length)
  let area = 0
  let work = 0
  for (let y = 0; y < hole.h; y++) {
    work += hole.w
    if (work >= STEP) {
      work = 0
      yield
    }
    const sy = hole.y + y - s.y
    if (sy < 0 || sy >= s.h) continue
    for (let x = 0; x < hole.w; x++) {
      const sx = hole.x + x - s.x
      if (sx < 0 || sx >= s.w) continue
      const i = y * hole.w + x
      const v = Math.floor((hole.mask[i]! * selection.bytes[sy * s.w + sx]! + 127) / 255)
      mask[i] = v
      if (v > 0) area++
    }
  }
  return { ...hole, mask, area }
}

function* floodFromBorder(wall: Uint8Array, w: number, h: number): Steps<Uint8Array> {
  const outside = new Uint8Array(wall.length)
  const open = (i: number) => wall[i] === 0 && outside[i] === 0
  const stack: number[] = []
  for (let x = 0; x < w; x++) stack.push(x, (h - 1) * w + x)
  for (let y = 0; y < h; y++) stack.push(y * w, y * w + w - 1)
  const scan = (row: number, x0: number, x1: number) => {
    let inRun = false
    for (let x = x0; x <= x1; x++) {
      const free = open(row + x)
      if (free && !inRun) stack.push(row + x)
      inRun = free
    }
  }
  let work = 0
  while (stack.length > 0) {
    if (work >= STEP) {
      work = 0
      yield
    }
    const i = stack.pop()!
    if (!open(i)) continue
    const y = Math.floor(i / w)
    const row = y * w
    let l = i - row
    let r = l
    while (l > 0 && open(row + l - 1)) l--
    while (r + 1 < w && open(row + r + 1)) r++
    outside.fill(1, row + l, row + r + 1)
    work += 3 * (r - l + 1)
    if (y > 0) scan(row - w, l, r)
    if (y + 1 < h) scan(row + w, l, r)
  }
  return outside
}

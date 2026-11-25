import type { Rect, Subpath } from '../model/types.ts'

const MAX_SIDE = 4096

const OPS: Record<NonNullable<Subpath['op']>, GlobalCompositeOperation> = {
  add: 'source-over',
  subtract: 'destination-out',
  intersect: 'destination-in',
  exclude: 'xor',
}

export function subpathBounds(subpaths: readonly Subpath[]): Rect | null {
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (const s of subpaths) {
    for (const a of s.anchors) {
      for (let k = 0; k < 6; k += 2) {
        x0 = Math.min(x0, a[k]!)
        x1 = Math.max(x1, a[k]!)
        y0 = Math.min(y0, a[k + 1]!)
        y1 = Math.max(y1, a[k + 1]!)
      }
    }
  }
  if (!(x1 >= x0)) return null
  const x = Math.floor(x0) - 2
  const y = Math.floor(y0) - 2
  return { x, y, w: Math.ceil(x1) + 2 - x, h: Math.ceil(y1) + 2 - y }
}

export function vectorCoverage(subpaths: readonly Subpath[], rect: Rect, invert: boolean): Uint8Array | null {
  if (rect.w <= 0 || rect.h <= 0 || rect.w > MAX_SIDE || rect.h > MAX_SIDE) return null
  const canvas = document.createElement('canvas')
  canvas.width = rect.w
  canvas.height = rect.h
  const ctx = canvas.getContext('2d')
  if (!ctx) return null
  ctx.translate(-rect.x, -rect.y)
  ctx.fillStyle = '#ffffff'
  subpaths.forEach((s, i) => {
    const op = s.op ?? 'add'
    if (i === 0 && (op === 'subtract' || op === 'intersect')) {
      ctx.globalCompositeOperation = 'source-over'
      ctx.fillRect(rect.x, rect.y, rect.w, rect.h)
    }
    const a = s.anchors
    if (a.length < 2) return
    ctx.beginPath()
    ctx.moveTo(a[0]![0], a[0]![1])
    for (let k = 1; k <= a.length; k++) {
      if (k === a.length && !s.closed) break
      const p = a[k - 1]!
      const q = a[k % a.length]!
      ctx.bezierCurveTo(p[4], p[5], q[2], q[3], q[0], q[1])
    }
    ctx.closePath()
    ctx.globalCompositeOperation = i === 0 && op !== 'exclude' ? (op === 'add' ? 'source-over' : OPS[op]) : OPS[op]
    ctx.fill()
  })
  const rgba = ctx.getImageData(0, 0, rect.w, rect.h).data
  const out = new Uint8Array(rect.w * rect.h)
  for (let i = 0; i < out.length; i++) out[i] = invert ? 255 - rgba[i * 4 + 3]! : rgba[i * 4 + 3]!
  return out
}

import { docToScreen, isTransformed, viewRotationMatrix } from '../../model/viewXf.ts'
import type { ViewState } from '../../model/display.ts'
import type { Rect } from '../../model/types.ts'
import { apply, invert, type Affine } from '../../model/geometry/affine.ts'
import { boxOf, rectCorners, type Box } from './damage.ts'

const ANTS_MAX = 2048

function ants(rect: Rect, bytes: Uint8Array): { canvas: HTMLCanvasElement; scale: number } {
  const scale = Math.min(1, ANTS_MAX / Math.max(rect.w, rect.h))
  const w = Math.max(1, Math.round(rect.w * scale))
  const h = Math.max(1, Math.round(rect.h * scale))
  const inside = (x: number, y: number) => {
    if (x < 0 || y < 0 || x >= w || y >= h) return false
    const sx = Math.min(rect.w - 1, Math.floor(x / scale))
    const sy = Math.min(rect.h - 1, Math.floor(y / scale))
    return bytes[sy * rect.w + sx]! >= 128
  }
  const image = new ImageData(w + 2, h + 2)
  for (let y = -1; y <= h; y++) {
    for (let x = -1; x <= w; x++) {
      const here = inside(x, y)
      if (here === inside(x + 1, y) && here === inside(x, y + 1) && here === inside(x + 1, y + 1)) continue
      const o = ((y + 1) * (w + 2) + (x + 1)) * 4
      const v = ((Math.floor((x + y) / 4) & 1) === 0) ? 0 : 255
      image.data[o] = v
      image.data[o + 1] = v
      image.data[o + 2] = v
      image.data[o + 3] = 255
    }
  }
  const canvas = document.createElement('canvas')
  canvas.width = w + 2
  canvas.height = h + 2
  canvas.getContext('2d')?.putImageData(image, 0, 0)
  return { canvas, scale }
}

export class CpuMarks {
  #selection: { rect: Rect; canvas: HTMLCanvasElement; scale: number } | null = null
  #selectionVersion = 0

  setSelection(rect: Rect | null, bytes?: Uint8Array): void {
    this.#selection = rect && bytes ? { rect, ...ants(rect, bytes) } : null
    this.#selectionVersion++
  }

  key(view: ViewState, viewKey: string): string {
    const sel = this.#selection && !view.hideSelection ? [this.#selectionVersion, view.selectionOffset.join(), view.selectionInverse?.join() ?? ''].join(';') : ''
    const c = view.cursor
    const cursor = c ? [c.x, c.y, c.radius].join() : ''
    const l = view.line
    const line = l ? [l.x0, l.y0, l.x1, l.y1].join() : ''
    return sel || cursor || line ? [viewKey, sel, cursor, line].join('/') : ''
  }

  draw(ctx: CanvasRenderingContext2D, view: ViewState, w: number, h: number, ox = 0, oy = 0): void {
    ctx.save()
    ctx.setTransform(1, 0, 0, 1, -ox, -oy)
    if (isTransformed(view)) {
      const [a, b, c, d, e, f] = viewRotationMatrix(view, w, h)
      ctx.transform(a, b, c, d, e, f)
    }
    this.#drawSelection(ctx, view)
    this.#drawCursor(ctx, view, ox, oy)
    ctx.restore()
  }

  #box(view: ViewState, w: number, h: number): Box | null {
    const points: Array<[number, number]> = []
    const sel = this.#selection
    if (sel && !view.hideSelection) {
      const m = 1 / sel.scale
      const fwd = view.selectionInverse ? invert(view.selectionInverse as Affine) : null
      const [ox, oy] = fwd ? [0, 0] : view.selectionOffset
      const area = { x: sel.rect.x + ox - m, y: sel.rect.y + oy - m, w: sel.canvas.width * m, h: sel.canvas.height * m }
      for (const [x, y] of rectCorners(area)) {
        const [dx, dy] = fwd ? apply(fwd, x, y) : [x, y]
        points.push(docToScreen(view, view.dpr, w, h, dx, dy))
      }
    }
    const c = view.cursor
    if (c) {
      const r = Math.max(c.radius * view.zoom * view.dpr, 2 * view.dpr) + 2 * view.dpr
      points.push([c.x - r, c.y - r], [c.x + r, c.y + r])
    }
    const l = view.line
    if (l) points.push([l.x0, l.y0], [l.x1, l.y1])
    return points.length ? boxOf(points, 2 * view.dpr + 2, w, h) : null
  }

  drawOverlay(octx: CanvasRenderingContext2D, view: ViewState, w: number, h: number, marks: string): void {
    const overlay = octx.canvas
    const box = marks ? this.#box(view, w, h) : null
    const bw = box ? box.x1 - box.x0 : 0
    const bh = box ? box.y1 - box.y0 : 0
    if (overlay.width !== bw || overlay.height !== bh) {
      overlay.width = bw
      overlay.height = bh
    } else if (bw > 0 && bh > 0) {
      octx.setTransform(1, 0, 0, 1, 0, 0)
      octx.clearRect(0, 0, bw, bh)
    }
    if (!box) return
    const dpr = view.dpr
    overlay.style.left = `${box.x0 / dpr}px`
    overlay.style.top = `${box.y0 / dpr}px`
    overlay.style.width = `${bw / dpr}px`
    overlay.style.height = `${bh / dpr}px`
    this.draw(octx, view, w, h, box.x0, box.y0)
  }

  #drawSelection(ctx: CanvasRenderingContext2D, view: ViewState): void {
    const sel = this.#selection
    if (!sel || view.hideSelection) return
    const s = view.zoom * view.dpr
    const [ox, oy] = view.selectionOffset
    ctx.imageSmoothingEnabled = false
    const fwd = view.selectionInverse ? invert(view.selectionInverse as Affine) : null
    if (fwd) {
      ctx.save()
      ctx.transform(s, 0, 0, s, view.panX, view.panY)
      ctx.transform(fwd[0], fwd[1], fwd[2], fwd[3], fwd[4], fwd[5])
      ctx.drawImage(sel.canvas, sel.rect.x - 1 / sel.scale, sel.rect.y - 1 / sel.scale, sel.canvas.width / sel.scale, sel.canvas.height / sel.scale)
      ctx.restore()
      return
    }
    const x = view.panX + (sel.rect.x + ox - 1 / sel.scale) * s
    const y = view.panY + (sel.rect.y + oy - 1 / sel.scale) * s
    ctx.drawImage(sel.canvas, x, y, (sel.canvas.width / sel.scale) * s, (sel.canvas.height / sel.scale) * s)
  }

  #drawCursor(ctx: CanvasRenderingContext2D, view: ViewState, ox: number, oy: number): void {
    ctx.setTransform(1, 0, 0, 1, -ox, -oy)
    ctx.lineWidth = view.dpr
    if (view.cursor) {
      const r = Math.max(view.cursor.radius * view.zoom * view.dpr, 2 * view.dpr)
      ctx.strokeStyle = 'rgba(0, 0, 0, 0.6)'
      ctx.beginPath()
      ctx.arc(view.cursor.x, view.cursor.y, r + view.dpr, 0, Math.PI * 2)
      ctx.stroke()
      ctx.strokeStyle = '#ffffff'
      ctx.beginPath()
      ctx.arc(view.cursor.x, view.cursor.y, r, 0, Math.PI * 2)
      ctx.stroke()
    }
    if (view.line) {
      ctx.strokeStyle = '#ffffff'
      ctx.beginPath()
      ctx.moveTo(view.line.x0, view.line.y0)
      ctx.lineTo(view.line.x1, view.line.y1)
      ctx.stroke()
    }
  }
}

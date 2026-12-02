import { applyViewRotation, isTransformed } from '../../model/viewXf.ts'
import type { ViewState } from '../../model/display.ts'
import { centres, intersectBox, type Box } from './damage.ts'

let checkerTile: { key: string; canvas: HTMLCanvasElement } | null = null

export function drawUnder(ctx: CanvasRenderingContext2D, box: Box, view: ViewState, background: string, w: number, h: number): void {
  const boards = view.artboards
  if (!boards?.length) {
    checker(ctx, box, view, w, h)
    return
  }
  ctx.fillStyle = background
  ctx.fillRect(box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0)
  const s = view.zoom * view.dpr
  for (const r of boards) {
    if (isTransformed(view)) {
      ctx.save()
      applyViewRotation(ctx, view, w, h)
      ctx.beginPath()
      ctx.rect(view.panX + r.x * s, view.panY + r.y * s, r.w * s, r.h * s)
      ctx.clip()
      ctx.setTransform(1, 0, 0, 1, 0, 0)
      checker(ctx, box, view, w, h)
      ctx.restore()
      continue
    }
    const [x0, x1] = centres(view.panX + r.x * s, view.panX + (r.x + r.w) * s)
    const [y0, y1] = centres(view.panY + r.y * s, view.panY + (r.y + r.h) * s)
    const inside = intersectBox(box, { x0, y0, x1, y1 })
    if (inside) checker(ctx, inside, view, w, h)
  }
}

function checker(ctx: CanvasRenderingContext2D, box: Box, view: ViewState, w: number, h: number): void {
  const bw = box.x1 - box.x0
  const bh = box.y1 - box.y0
  if (view.checker.cell <= 0) {
    const v = Math.round(view.checker.light * 255)
    ctx.fillStyle = `rgb(${v},${v},${v})`
    ctx.fillRect(box.x0, box.y0, bw, bh)
    return
  }
  const source = checkerSource(view, w, h)
  if (source) ctx.drawImage(source, box.x0, box.y0, bw, bh, box.x0, box.y0, bw, bh)
}

function checkerSource(view: ViewState, w: number, h: number): HTMLCanvasElement | null {
  if (w <= 0 || h <= 0) return null
  const cell = Math.max(1, Math.round(view.checker.cell * view.dpr))
  const light = Math.round(view.checker.light * 255)
  const dark = Math.round(view.checker.dark * 255)
  const key = [w, h, cell, light, dark].join()
  if (checkerTile?.key === key) return checkerTile.canvas
  const canvas = checkerTile?.canvas ?? document.createElement('canvas')
  canvas.width = w
  canvas.height = h
  const image = new ImageData(w, h)
  const px = new Uint32Array(image.data.buffer)
  const grey = (v: number) => (0xff000000 | (v << 16) | (v << 8) | v) >>> 0
  const rows = [0, 1].map((phase) => Uint32Array.from({ length: w }, (_, x) => grey(((Math.floor(x / cell) + phase) & 1) === 0 ? light : dark)))
  for (let y = 0; y < h; y++) px.set(rows[Math.floor(y / cell) & 1]!, y * w)
  canvas.getContext('2d')?.putImageData(image, 0, 0)
  checkerTile = { key, canvas }
  return canvas
}

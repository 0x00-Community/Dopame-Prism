import { applyViewRotation } from '../core/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../core/actions.ts'
import { useApp, useDoc } from '../core/store.ts'

type Box = { readonly x: number; readonly y: number; readonly w: number; readonly h: number }

const HANDLES: ReadonlyArray<readonly [number, number]> = [
  [-1, -1],
  [0, -1],
  [1, -1],
  [1, 0],
  [1, 1],
  [0, 1],
  [-1, 1],
  [-1, 0],
]

function handlePoint(box: Box, h: readonly [number, number]): [number, number] {
  return [box.x + ((h[0] + 1) / 2) * box.w, box.y + ((h[1] + 1) / 2) * box.h]
}

export function cropHandleAt(box: Box, x: number, y: number, radius: number): readonly [number, number] | null {
  return HANDLES.find((h) => {
    const [hx, hy] = handlePoint(box, h)
    return Math.abs(hx - x) <= radius && Math.abs(hy - y) <= radius
  }) ?? null
}

export function CropOverlay() {
  const doc = useDoc()
  const crop = useApp((s) => s.crop)
  const tool = useApp((s) => s.tool)
  const ref = useRef<HTMLCanvasElement>(null)
  const active = !!doc && !!crop && tool === 'crop'
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !crop) return
    const dpr = viewport.dpr
    const w = Math.round(viewport.width * dpr)
    const h = Math.round(viewport.height * dpr)
    if (canvas.width !== w) canvas.width = w
    if (canvas.height !== h) canvas.height = h
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, w, h)
    if (doc) applyViewRotation(ctx, doc.view, w, h)
    const s = doc.view.zoom * dpr
    const sx = (x: number) => Math.round(x * s + doc.view.panX)
    const sy = (y: number) => Math.round(y * s + doc.view.panY)
    const cx0 = sx(0)
    const cy0 = sy(0)
    const cx1 = sx(doc.snapshot.width)
    const cy1 = sy(doc.snapshot.height)
    const bx0 = sx(crop.x)
    const by0 = sy(crop.y)
    const bx1 = sx(crop.x + crop.w)
    const by1 = sy(crop.y + crop.h)
    ctx.fillStyle = 'rgba(0, 0, 0, 0.55)'
    ctx.fillRect(cx0, cy0, cx1 - cx0, by0 - cy0)
    ctx.fillRect(cx0, by1, cx1 - cx0, cy1 - by1)
    ctx.fillRect(cx0, by0, bx0 - cx0, by1 - by0)
    ctx.fillRect(bx1, by0, cx1 - bx1, by1 - by0)
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.45)'
    ctx.lineWidth = dpr
    ctx.beginPath()
    for (let i = 1; i < 3; i++) {
      const x = bx0 + ((bx1 - bx0) * i) / 3
      const y = by0 + ((by1 - by0) * i) / 3
      ctx.moveTo(x + 0.5, by0)
      ctx.lineTo(x + 0.5, by1)
      ctx.moveTo(bx0, y + 0.5)
      ctx.lineTo(bx1, y + 0.5)
    }
    ctx.stroke()
    ctx.strokeStyle = '#ffffff'
    ctx.strokeRect(bx0 + 0.5, by0 + 0.5, bx1 - bx0 - 1, by1 - by0 - 1)
    const len = 14 * dpr
    const thick = 3 * dpr
    ctx.fillStyle = '#ffffff'
    for (const hd of HANDLES) {
      const [hx, hy] = handlePoint(crop, hd)
      const px = sx(hx)
      const py = sy(hy)
      if (hd[0] !== 0 && hd[1] !== 0) {
        ctx.fillRect(hd[0] < 0 ? px : px - len, hd[1] < 0 ? py : py - thick, len, thick)
        ctx.fillRect(hd[0] < 0 ? px : px - thick, hd[1] < 0 ? py : py - len, thick, len)
      } else if (hd[0] === 0) ctx.fillRect(px - len / 2, hd[1] < 0 ? py : py - thick, len, thick)
      else ctx.fillRect(hd[0] < 0 ? px : px - thick, py - len / 2, thick, len)
    }
  })
  if (!active) return null
  return <canvas ref={ref} className="transform-overlay" />
}

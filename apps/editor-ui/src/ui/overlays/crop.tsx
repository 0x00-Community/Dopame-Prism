import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'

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

export function PerspectiveCropOverlay() {
  const doc = useDoc()
  const quad = useApp((s) => s.perspCrop)
  const tool = useApp((s) => s.tool)
  const ref = useRef<HTMLCanvasElement>(null)
  const active = !!doc && !!quad && tool === 'perspectiveCrop'
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !quad) return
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
    const sx = (x: number) => x * s + doc.view.panX
    const sy = (y: number) => y * s + doc.view.panY
    const at = (u: number, v: number): [number, number] => {
      const top = [quad[0][0] + (quad[1][0] - quad[0][0]) * u, quad[0][1] + (quad[1][1] - quad[0][1]) * u]
      const bottom = [quad[3][0] + (quad[2][0] - quad[3][0]) * u, quad[3][1] + (quad[2][1] - quad[3][1]) * u]
      return [sx(top[0]! + (bottom[0]! - top[0]!) * v), sy(top[1]! + (bottom[1]! - top[1]!) * v)]
    }
    ctx.beginPath()
    ctx.rect(sx(0), sy(0), doc.snapshot.width * s, doc.snapshot.height * s)
    quad.forEach((p, i) => (i === 0 ? ctx.moveTo(sx(p[0]), sy(p[1])) : ctx.lineTo(sx(p[0]), sy(p[1]))))
    ctx.closePath()
    ctx.fillStyle = 'rgba(0, 0, 0, 0.45)'
    ctx.fill('evenodd')
    ctx.beginPath()
    for (const t of [1 / 3, 2 / 3]) {
      ctx.moveTo(...at(t, 0))
      ctx.lineTo(...at(t, 1))
      ctx.moveTo(...at(0, t))
      ctx.lineTo(...at(1, t))
    }
    ctx.lineWidth = dpr
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.45)'
    ctx.stroke()
    ctx.beginPath()
    quad.forEach((p, i) => (i === 0 ? ctx.moveTo(sx(p[0]), sy(p[1])) : ctx.lineTo(sx(p[0]), sy(p[1]))))
    ctx.closePath()
    ctx.strokeStyle = '#ffffff'
    ctx.stroke()
    const r = 4 * dpr
    for (const p of quad) {
      ctx.fillStyle = '#ffffff'
      ctx.fillRect(sx(p[0]) - r, sy(p[1]) - r, 2 * r, 2 * r)
      ctx.strokeStyle = 'rgba(0, 0, 0, 0.7)'
      ctx.strokeRect(sx(p[0]) - r + 0.5, sy(p[1]) - r + 0.5, 2 * r - 1, 2 * r - 1)
    }
  })
  if (!active) return null
  return <canvas ref={ref} className="transform-overlay" />
}

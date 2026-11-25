import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { tiltAxes, tiltHandles } from '../../model/geometry/tiltShift.ts'

export function TiltShiftOverlay() {
  const doc = useDoc()
  const t = useApp((s) => s.tiltShift)
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !t) return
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
    const zoom = doc.view.zoom
    const toScreen = (x: number, y: number): [number, number] => [x * zoom * dpr + doc.view.panX, y * zoom * dpr + doc.view.panY]
    const { d, n } = tiltAxes(t)
    const reach = Math.hypot(doc.snapshot.width, doc.snapshot.height)
    const line = (offset: number, dashed: boolean) => {
      const cx = t.x + n[0] * offset
      const cy = t.y + n[1] * offset
      const [ax, ay] = toScreen(cx - d[0] * reach, cy - d[1] * reach)
      const [bx, by] = toScreen(cx + d[0] * reach, cy + d[1] * reach)
      ctx.setLineDash(dashed ? [6 * dpr, 5 * dpr] : [])
      ctx.beginPath()
      ctx.moveTo(ax, ay)
      ctx.lineTo(bx, by)
      ctx.stroke()
    }
    ctx.lineWidth = dpr
    ctx.strokeStyle = 'rgba(255,255,255,0.9)'
    const [x0, y0] = toScreen(0, 0)
    const [x1, y1] = toScreen(doc.snapshot.width, doc.snapshot.height)
    ctx.save()
    ctx.beginPath()
    ctx.rect(x0, y0, x1 - x0, y1 - y0)
    ctx.clip()
    for (const s of [-1, 1]) {
      line(s * (t.focus / 2), false)
      line(s * (t.focus / 2 + t.transition), true)
    }
    ctx.restore()
    ctx.setLineDash([])
    const handles = tiltHandles(t, zoom)
    const dot = (x: number, y: number, r: number, fill: string) => {
      const [sx, sy] = toScreen(x, y)
      ctx.fillStyle = fill
      ctx.beginPath()
      ctx.arc(sx, sy, r * dpr, 0, Math.PI * 2)
      ctx.fill()
      ctx.strokeStyle = 'rgba(0,0,0,0.7)'
      ctx.stroke()
    }
    dot(...handles.centre, 7, 'rgba(255,255,255,0.95)')
    dot(...handles.centre, 3, 'rgba(45,123,229,1)')
    dot(...handles.focus, 4, '#ffffff')
    dot(...handles.transition, 4, '#ffffff')
    dot(...handles.rotate, 4, '#2d7be5')
  })
  if (!doc || !t) return null
  return <canvas ref={ref} className="transform-overlay" />
}

import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { tiltAxes, tiltHandles } from '../../model/geometry/tiltShift.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'
import { docToOverlay } from './overlayFrame.ts'
import { centrePin, GUIDE_STROKE, guideDash, handleDot } from './blurGallery.ts'

export function TiltShiftOverlay() {
  const doc = useDoc()
  const t = useApp((s) => s.tiltShift)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc || !t) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr } = frame
    const zoom = doc.view.zoom
    const toScreen = docToOverlay(doc.view, dpr)
    const { d, n } = tiltAxes(t)
    const reach = Math.hypot(doc.snapshot.width, doc.snapshot.height)
    const line = (offset: number, dashed: boolean) => {
      const cx = t.x + n[0] * offset
      const cy = t.y + n[1] * offset
      const [ax, ay] = toScreen(cx - d[0] * reach, cy - d[1] * reach)
      const [bx, by] = toScreen(cx + d[0] * reach, cy + d[1] * reach)
      ctx.setLineDash(guideDash(dpr, dashed))
      ctx.beginPath()
      ctx.moveTo(ax, ay)
      ctx.lineTo(bx, by)
      ctx.stroke()
    }
    ctx.lineWidth = dpr
    ctx.strokeStyle = GUIDE_STROKE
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
    const dot = handleDot(ctx, toScreen, dpr)
    centrePin(dot, handles.centre)
    dot(...handles.focus, 4, '#ffffff')
    dot(...handles.transition, 4, '#ffffff')
    dot(...handles.rotate, 4, '#2d7be5')
  })
  if (!doc || !t) return null
  return <canvas ref={ref} className="transform-overlay" />
}

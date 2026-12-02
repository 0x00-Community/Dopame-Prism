import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { irisHandles, irisPoint } from '../../model/geometry/tiltShift.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'
import { docToOverlay } from './overlayFrame.ts'
import { centrePin, GUIDE_STROKE, guideDash, handleDot } from './blurGallery.ts'

export function IrisOverlay() {
  const doc = useDoc()
  const iris = useApp((s) => s.iris)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc || !iris) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr } = frame
    const zoom = doc.view.zoom
    const toScreen = docToOverlay(doc.view, dpr)
    const ellipse = (scale: number, dashed: boolean) => {
      ctx.setLineDash(guideDash(dpr, dashed))
      ctx.beginPath()
      for (let k = 0; k <= 72; k++) {
        const t = (k / 72) * Math.PI * 2
        const [sx, sy] = toScreen(...irisPoint(iris, Math.cos(t) * iris.rx * scale, Math.sin(t) * iris.ry * scale))
        if (k === 0) ctx.moveTo(sx, sy)
        else ctx.lineTo(sx, sy)
      }
      ctx.stroke()
    }
    ctx.lineWidth = dpr
    ctx.strokeStyle = GUIDE_STROKE
    ellipse(1, false)
    ellipse(iris.focus, true)
    ctx.setLineDash([])
    const handles = irisHandles(iris, zoom)
    const dot = handleDot(ctx, toScreen, dpr)
    centrePin(dot, handles.centre)
    dot(...handles.rx, 4, '#ffffff')
    dot(...handles.ry, 4, '#ffffff')
    dot(...handles.focus, 4, '#ffffff')
    dot(...handles.rotate, 4, '#2d7be5')
  })
  if (!doc || !iris) return null
  return <canvas ref={ref} className="transform-overlay" />
}

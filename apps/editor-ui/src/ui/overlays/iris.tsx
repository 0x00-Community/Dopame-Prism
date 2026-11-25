import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { irisHandles, irisPoint } from '../../model/geometry/tiltShift.ts'

export function IrisOverlay() {
  const doc = useDoc()
  const iris = useApp((s) => s.iris)
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !iris) return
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
    const ellipse = (scale: number, dashed: boolean) => {
      ctx.setLineDash(dashed ? [6 * dpr, 5 * dpr] : [])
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
    ctx.strokeStyle = 'rgba(255,255,255,0.9)'
    ellipse(1, false)
    ellipse(iris.focus, true)
    ctx.setLineDash([])
    const handles = irisHandles(iris, zoom)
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
    dot(...handles.rx, 4, '#ffffff')
    dot(...handles.ry, 4, '#ffffff')
    dot(...handles.focus, 4, '#ffffff')
    dot(...handles.rotate, 4, '#2d7be5')
  })
  if (!doc || !iris) return null
  return <canvas ref={ref} className="transform-overlay" />
}

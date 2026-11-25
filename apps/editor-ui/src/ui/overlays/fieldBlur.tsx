import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'

export function FieldBlurOverlay() {
  const doc = useDoc()
  const f = useApp((s) => s.fieldBlur)
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !f) return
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
    f.pins.forEach((p, i) => {
      const sx = p.x * doc.view.zoom * dpr + doc.view.panX
      const sy = p.y * doc.view.zoom * dpr + doc.view.panY
      ctx.lineWidth = 3 * dpr
      ctx.strokeStyle = 'rgba(0,0,0,0.45)'
      ctx.beginPath()
      ctx.arc(sx, sy, 16 * dpr, 0, Math.PI * 2)
      ctx.stroke()
      ctx.strokeStyle = i === f.selected ? '#ffd400' : '#ffffff'
      ctx.beginPath()
      ctx.arc(sx, sy, 16 * dpr, -Math.PI / 2, -Math.PI / 2 + (Math.min(500, p.blur) / 100) * Math.PI * 2 * 0.999)
      ctx.stroke()
      ctx.fillStyle = '#ffffff'
      ctx.beginPath()
      ctx.arc(sx, sy, 5 * dpr, 0, Math.PI * 2)
      ctx.fill()
      ctx.fillStyle = 'rgba(45,123,229,1)'
      ctx.beginPath()
      ctx.arc(sx, sy, 2.5 * dpr, 0, Math.PI * 2)
      ctx.fill()
    })
  })
  if (!doc || !f) return null
  return <canvas ref={ref} className="transform-overlay" />
}

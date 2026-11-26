import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'

const STROKE = 'rgb(255, 48, 160)'

export function RemoveStrokesOverlay() {
  const doc = useDoc()
  const draft = useApp((s) => s.removeDraft)
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !draft) return
    const dpr = viewport.dpr
    const w = Math.round(viewport.width * dpr)
    const h = Math.round(viewport.height * dpr)
    if (canvas.width !== w) canvas.width = w
    if (canvas.height !== h) canvas.height = h
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, w, h)
    applyViewRotation(ctx, doc.view, w, h)
    const scale = doc.view.zoom * dpr
    ctx.translate(doc.view.panX, doc.view.panY)
    ctx.scale(scale, scale)
    ctx.strokeStyle = STROKE
    ctx.fillStyle = STROKE
    ctx.lineCap = 'round'
    ctx.lineJoin = 'round'
    for (const stroke of draft.strokes) {
      const d = stroke.dabs
      if (d.length < 2) continue
      if (d.length === 2) {
        ctx.beginPath()
        ctx.arc(d[0]!, d[1]!, stroke.size / 2, 0, Math.PI * 2)
        ctx.fill()
        continue
      }
      ctx.lineWidth = stroke.size
      ctx.beginPath()
      ctx.moveTo(d[0]!, d[1]!)
      for (let i = 2; i + 1 < d.length; i += 2) ctx.lineTo(d[i]!, d[i + 1]!)
      ctx.stroke()
    }
  })
  if (!doc || !draft) return null
  return <canvas ref={ref} className="transform-overlay remove-overlay" />
}

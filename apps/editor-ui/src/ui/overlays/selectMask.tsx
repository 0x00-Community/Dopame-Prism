import { applyViewRotation } from '../../model/viewXf.ts'
import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'

const TINT = { refine: 'rgba(120, 200, 255, 0.5)', add: 'rgba(255, 255, 255, 0.55)', subtract: 'rgba(0, 0, 0, 0.55)' } as const

export function SelectMaskOverlay() {
  const doc = useDoc()
  const live = useApp((s) => s.selectMask?.live ?? s.selectMask?.pending ?? null)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc) return
    const frame = begin()
    if (!frame) return
    const { ctx, dpr, w, h } = frame
    if (!live) return
    applyViewRotation(ctx, doc.view, w, h)
    const scale = doc.view.zoom * dpr
    ctx.translate(doc.view.panX, doc.view.panY)
    ctx.scale(scale, scale)
    const p = live.points
    ctx.strokeStyle = TINT[live.kind]
    ctx.fillStyle = TINT[live.kind]
    ctx.lineCap = 'round'
    ctx.lineJoin = 'round'
    if (p.length === 2) {
      ctx.beginPath()
      ctx.arc(p[0]!, p[1]!, live.size / 2, 0, Math.PI * 2)
      ctx.fill()
      return
    }
    ctx.lineWidth = live.size
    ctx.beginPath()
    ctx.moveTo(p[0]!, p[1]!)
    for (let i = 2; i + 1 < p.length; i += 2) ctx.lineTo(p[i]!, p[i + 1]!)
    ctx.stroke()
  })
  if (!doc || !live) return null
  return <canvas ref={ref} className="transform-overlay" />
}

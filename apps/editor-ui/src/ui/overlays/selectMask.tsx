import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'

const TINT = { refine: 'rgba(120, 200, 255, 0.5)', add: 'rgba(255, 255, 255, 0.55)', subtract: 'rgba(0, 0, 0, 0.55)' } as const

export function SelectMaskOverlay() {
  const doc = useDoc()
  const live = useApp((s) => s.selectMask?.live ?? s.selectMask?.pending ?? null)
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc) return
    const dpr = viewport.dpr
    const w = Math.round(viewport.width * dpr)
    const h = Math.round(viewport.height * dpr)
    if (canvas.width !== w) canvas.width = w
    if (canvas.height !== h) canvas.height = h
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, w, h)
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

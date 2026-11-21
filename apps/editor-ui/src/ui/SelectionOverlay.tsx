import { useEffect, useRef } from 'react'
import { viewport } from '../core/actions.ts'
import { useApp, useDoc } from '../core/store.ts'

export function SelectionOverlay() {
  const doc = useDoc()
  const draft = useApp((s) => s.draft)
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !draft || draft.kind === 'move') return
    const dpr = viewport.dpr
    const w = Math.round(viewport.width * dpr)
    const h = Math.round(viewport.height * dpr)
    if (canvas.width !== w) canvas.width = w
    if (canvas.height !== h) canvas.height = h
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, w, h)
    const scale = doc.view.zoom * dpr
    const sx = (x: number) => x * scale + doc.view.panX
    const sy = (y: number) => y * scale + doc.view.panY
    ctx.beginPath()
    if (!('points' in draft)) {
      if (draft.kind === 'rect') ctx.rect(Math.round(sx(draft.x)) + 0.5, Math.round(sy(draft.y)) + 0.5, Math.round(draft.w * scale), Math.round(draft.h * scale))
      else ctx.ellipse(sx(draft.x + draft.w / 2), sy(draft.y + draft.h / 2), (draft.w / 2) * scale, (draft.h / 2) * scale, 0, 0, Math.PI * 2)
    } else {
      const pts = draft.points
      for (let i = 0; i + 1 < pts.length; i += 2) {
        const x = sx(pts[i]!)
        const y = sy(pts[i + 1]!)
        if (i === 0) ctx.moveTo(x, y)
        else ctx.lineTo(x, y)
      }
      if (draft.cursor) ctx.lineTo(sx(draft.cursor[0]), sy(draft.cursor[1]))
    }
    ctx.lineWidth = dpr
    ctx.setLineDash([])
    ctx.strokeStyle = '#ffffff'
    ctx.stroke()
    ctx.setLineDash([4 * dpr, 4 * dpr])
    ctx.strokeStyle = '#000000'
    ctx.stroke()
    if (draft.kind === 'polygon' && draft.points.length >= 2) {
      ctx.setLineDash([])
      ctx.beginPath()
      ctx.arc(sx(draft.points[0]!), sy(draft.points[1]!), 3 * dpr, 0, Math.PI * 2)
      ctx.fillStyle = '#ffffff'
      ctx.fill()
      ctx.stroke()
    }
  })
  if (!doc || !draft || draft.kind === 'move') return null
  return <canvas ref={ref} className="transform-overlay" />
}

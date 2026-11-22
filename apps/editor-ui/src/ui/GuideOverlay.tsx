import { useEffect, useRef } from 'react'
import { viewport } from '../core/actions.ts'
import { guidesOf } from '../core/guides.ts'
import { useApp, useDoc } from '../core/store.ts'

// Guides as Photoshop draws them: 1 px cyan lines across the view; the one being
// dragged from a ruler as well.
export function GuideOverlay() {
  const doc = useDoc()
  const show = useApp((s) => s.showGuides)
  useApp((s) => s.guides)
  const draft = useApp((s) => s.guideDrag)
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
    if (!show) return
    const scale = doc.view.zoom * dpr
    const g = guidesOf(doc)
    ctx.lineWidth = Math.max(1, Math.round(dpr))
    ctx.strokeStyle = '#00ffff'
    ctx.beginPath()
    const line = (axis: 'h' | 'v', pos: number) => {
      if (axis === 'v') {
        const x = Math.round(pos * scale + doc.view.panX) + 0.5
        ctx.moveTo(x, 0)
        ctx.lineTo(x, h)
      } else {
        const y = Math.round(pos * scale + doc.view.panY) + 0.5
        ctx.moveTo(0, y)
        ctx.lineTo(w, y)
      }
    }
    g.v.forEach((x, i) => (draft?.axis === 'v' && draft.index === i ? null : line('v', x)))
    g.h.forEach((y, i) => (draft?.axis === 'h' && draft.index === i ? null : line('h', y)))
    if (draft) line(draft.axis, draft.pos)
    ctx.stroke()
  })
  if (!doc) return null
  return <canvas ref={ref} className="transform-overlay" />
}

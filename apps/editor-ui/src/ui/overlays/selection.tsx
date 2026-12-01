import { flatten } from '../../model/paths.ts'
import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { shapeOutline } from '../../model/shapeOutline.ts'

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
    if (doc) applyViewRotation(ctx, doc.view, w, h)
    const scale = doc.view.zoom * dpr
    const sx = (x: number) => x * scale + doc.view.panX
    const sy = (y: number) => y * scale + doc.view.panY
    if (draft.kind === 'customShape') {
      ctx.beginPath()
      for (const line of flatten(draft.subpaths)) {
        for (let i = 0; i + 1 < line.length; i += 2) {
          if (i === 0) ctx.moveTo(sx(line[i]!), sy(line[i + 1]!))
          else ctx.lineTo(sx(line[i]!), sy(line[i + 1]!))
        }
        ctx.closePath()
      }
      ctx.fillStyle = `rgba(${draft.fill[0]},${draft.fill[1]},${draft.fill[2]},0.85)`
      ctx.fill('evenodd')
      ctx.lineWidth = dpr
      ctx.strokeStyle = '#2f80ed'
      ctx.stroke()
      return
    }
    if (draft.kind === 'shape') {
      const x = sx(draft.x)
      const y = sy(draft.y)
      const w = draft.w * scale
      const h = draft.h * scale
      ctx.beginPath()
      const { sides, star, weight } = draft
      const outline = shapeOutline({ kind: draft.shape, x: draft.x, y: draft.y, w: draft.w, h: draft.h, sides, star, weight, radius: draft.radius })
      if (outline) {
        for (let i = 0; i < outline.length; i += 2) ctx.lineTo(sx(outline[i]!), sy(outline[i + 1]!))
        ctx.closePath()
      } else if (draft.shape === 'ellipse') ctx.ellipse(x + w / 2, y + h / 2, w / 2, h / 2, 0, 0, Math.PI * 2)
      else if (draft.shape === 'rounded_rect') ctx.roundRect(x, y, w, h, Math.min(draft.radius * scale, w / 2, h / 2))
      else ctx.rect(x, y, w, h)
      ctx.fillStyle = `rgba(${draft.fill[0]},${draft.fill[1]},${draft.fill[2]},0.85)`
      ctx.fill()
      ctx.lineWidth = dpr
      ctx.strokeStyle = '#2f80ed'
      ctx.stroke()
      return
    }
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
      const live = 'live' in draft ? draft.live : undefined
      if (live && live.length) for (let i = 0; i + 1 < live.length; i += 2) ctx.lineTo(sx(live[i]!), sy(live[i + 1]!))
      else if (draft.cursor) ctx.lineTo(sx(draft.cursor[0]), sy(draft.cursor[1]))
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

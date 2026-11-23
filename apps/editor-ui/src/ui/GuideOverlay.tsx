import { useEffect, useRef } from 'react'
import { viewport } from '../core/actions.ts'
import { guidesOf } from '../core/guides.ts'
import { useApp, useDoc } from '../core/store.ts'

// Guides as Photoshop draws them: 1 px cyan lines across the view; the one being
// dragged from a ruler as well.
export function GuideOverlay() {
  const doc = useDoc()
  const show = useApp((s) => s.showGuides)
  const showGrid = useApp((s) => s.showGrid)
  const spacing = useApp((s) => s.gridSpacing)
  const subdivisions = useApp((s) => s.gridSubdivisions)
  const grid = showGrid ? { spacing, sub: subdivisions } : null
  useApp((s) => s.guides)
  const draft = useApp((s) => s.guideDrag)
  const ruler = useApp((s) => (s.tool === 'ruler' ? s.ruler : null))
  const samplers = useApp((s) => s.samplers)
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
    const scale = doc.view.zoom * dpr
    if (grid) {
      // Photoshop's default grid: grey lines, dotted subdivisions, over the canvas only.
      const x0 = doc.view.panX
      const y0 = doc.view.panY
      const x1 = x0 + doc.snapshot.width * scale
      const y1 = y0 + doc.snapshot.height * scale
      const step = grid.spacing / Math.max(1, grid.sub)
      const lines = (major: boolean) => {
        ctx.beginPath()
        for (let k = 0, v = 0; v <= doc.snapshot.width; k++, v = k * step) {
          if ((k % grid.sub === 0) !== major) continue
          const x = Math.round(v * scale + x0) + 0.5
          ctx.moveTo(x, y0)
          ctx.lineTo(x, y1)
        }
        for (let k = 0, v = 0; v <= doc.snapshot.height; k++, v = k * step) {
          if ((k % grid.sub === 0) !== major) continue
          const y = Math.round(v * scale + y0) + 0.5
          ctx.moveTo(x0, y)
          ctx.lineTo(x1, y)
        }
        ctx.stroke()
      }
      ctx.lineWidth = Math.max(1, Math.round(dpr))
      if (step * scale >= 4 * dpr) {
        ctx.strokeStyle = 'rgba(128, 128, 128, 0.45)'
        ctx.setLineDash([2 * dpr, 2 * dpr])
        lines(false)
        ctx.setLineDash([])
      }
      ctx.strokeStyle = 'rgba(128, 128, 128, 0.85)'
      lines(true)
    }
    samplers.forEach((sp, i) => {
      // Color samplers: Photoshop's numbered target markers.
      const x = (sp.x + 0.5) * scale + doc.view.panX
      const y = (sp.y + 0.5) * scale + doc.view.panY
      for (const [color, width] of [['rgba(0, 0, 0, 0.7)', 3], ['#ffffff', 1]] as const) {
        ctx.strokeStyle = color
        ctx.lineWidth = width * dpr
        ctx.beginPath()
        ctx.arc(x, y, 5 * dpr, 0, Math.PI * 2)
        ctx.moveTo(x - 9 * dpr, y)
        ctx.lineTo(x - 2 * dpr, y)
        ctx.moveTo(x + 2 * dpr, y)
        ctx.lineTo(x + 9 * dpr, y)
        ctx.moveTo(x, y - 9 * dpr)
        ctx.lineTo(x, y - 2 * dpr)
        ctx.moveTo(x, y + 2 * dpr)
        ctx.lineTo(x, y + 9 * dpr)
        ctx.stroke()
      }
      ctx.font = `${11 * dpr}px sans-serif`
      ctx.fillStyle = '#000000'
      ctx.fillText(String(i + 1), x + 7 * dpr + 1, y + 14 * dpr + 1)
      ctx.fillStyle = '#ffffff'
      ctx.fillText(String(i + 1), x + 7 * dpr, y + 14 * dpr)
    })
    if (ruler) {
      // The Ruler tool's line with Photoshop's end crosses.
      const ax = ruler.x0 * scale + doc.view.panX
      const ay = ruler.y0 * scale + doc.view.panY
      const bx = ruler.x1 * scale + doc.view.panX
      const by = ruler.y1 * scale + doc.view.panY
      for (const [color, width] of [['rgba(0, 0, 0, 0.6)', 3], ['#ffffff', 1]] as const) {
        ctx.strokeStyle = color
        ctx.lineWidth = width * dpr
        ctx.beginPath()
        ctx.moveTo(ax, ay)
        ctx.lineTo(bx, by)
        for (const [x, y] of [[ax, ay], [bx, by]] as const) {
          ctx.moveTo(x - 5 * dpr, y)
          ctx.lineTo(x + 5 * dpr, y)
          ctx.moveTo(x, y - 5 * dpr)
          ctx.lineTo(x, y + 5 * dpr)
        }
        ctx.stroke()
      }
    }
    if (!show) return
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

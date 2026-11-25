import { applyViewRotation, visibleDocRect } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { guidesOf, selectedGuide } from '../../actions/guides.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { extraShown } from '../../state/extras.ts'
import { contentBounds } from '../../model/layerTree.ts'

export function GuideOverlay() {
  const doc = useDoc()
  const show = useApp((s) => extraShown(s, 'guides'))
  const showGrid = useApp((s) => extraShown(s, 'grid'))
  const pixelGrid = useApp((s) => extraShown(s, 'pixelGrid'))
  const layerEdges = useApp((s) => extraShown(s, 'layerEdges'))
  const layerOffset = useApp((s) => s.layerOffset)
  const spacing = useApp((s) => s.gridSpacing)
  const subdivisions = useApp((s) => s.gridSubdivisions)
  const grid = showGrid ? { spacing, sub: subdivisions } : null
  const draft = useApp((s) => s.guideDrag)
  const preview = useApp((s) => s.guidePreview)
  const ruler = useApp((s) => (s.tool === 'ruler' ? s.ruler : null))
  const samplers = useApp((s) => s.samplers)
  const picked = useApp((s) => (s.tool === 'move' && !s.guidePreview ? s.guideSelected : null))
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
    if (doc) applyViewRotation(ctx, doc.view, w, h)
    const scale = doc.view.zoom * dpr
    if (pixelGrid && doc.view.zoom >= 5) {
      const seen = visibleDocRect(doc.view, dpr, w, h)
      const px0 = Math.max(0, Math.floor(seen.x0))
      const px1 = Math.min(doc.snapshot.width, Math.ceil(seen.x1))
      const py0 = Math.max(0, Math.floor(seen.y0))
      const py1 = Math.min(doc.snapshot.height, Math.ceil(seen.y1))
      const top = py0 * scale + doc.view.panY
      const bottom = py1 * scale + doc.view.panY
      const left = px0 * scale + doc.view.panX
      const right = px1 * scale + doc.view.panX
      ctx.beginPath()
      for (let x = px0; x <= px1; x++) {
        const sx = Math.round(x * scale + doc.view.panX) + 0.5
        ctx.moveTo(sx, top)
        ctx.lineTo(sx, bottom)
      }
      for (let y = py0; y <= py1; y++) {
        const sy = Math.round(y * scale + doc.view.panY) + 0.5
        ctx.moveTo(left, sy)
        ctx.lineTo(right, sy)
      }
      ctx.lineWidth = 1
      ctx.strokeStyle = 'rgba(140, 140, 140, 0.4)'
      ctx.stroke()
    }
    if (grid) {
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
    const active = layerEdges ? doc.layers.find((n) => n.id === doc.activeLayerId) : undefined
    const edge = active ? contentBounds(active) : null
    if (edge && edge.w > 0 && edge.h > 0) {
      const moving = layerOffset?.ids.includes(active!.id) ? layerOffset : null
      const ex = Math.round((edge.x + (moving?.dx ?? 0)) * scale + doc.view.panX) + 0.5
      const ey = Math.round((edge.y + (moving?.dy ?? 0)) * scale + doc.view.panY) + 0.5
      ctx.lineWidth = Math.max(1, Math.round(dpr))
      ctx.strokeStyle = '#2f80ed'
      ctx.strokeRect(ex, ey, Math.round(edge.w * scale), Math.round(edge.h * scale))
    }
    samplers.forEach((sp, i) => {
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
    const g = preview ?? guidesOf(doc)
    ctx.lineWidth = Math.max(1, Math.round(dpr))
    ctx.strokeStyle = '#00ffff'
    ctx.beginPath()
    const reach = Math.max(w, h)
    const line = (axis: 'h' | 'v', pos: number) => {
      if (axis === 'v') {
        const x = Math.round(pos * scale + doc.view.panX) + 0.5
        ctx.moveTo(x, -reach)
        ctx.lineTo(x, h + reach)
      } else {
        const y = Math.round(pos * scale + doc.view.panY) + 0.5
        ctx.moveTo(-reach, y)
        ctx.lineTo(w + reach, y)
      }
    }
    const sel = picked ? selectedGuide(doc) : null
    const skip = (axis: 'h' | 'v', i: number) => (draft?.from?.axis === axis && draft.from.index === i) || (sel?.axis === axis && sel.index === i)
    g.v.forEach((x, i) => (skip('v', i) ? null : line('v', x)))
    g.h.forEach((y, i) => (skip('h', i) ? null : line('h', y)))
    if (draft) line(draft.axis, draft.pos)
    ctx.stroke()
    if (sel && !draft) {
      ctx.strokeStyle = '#2d7be5'
      ctx.lineWidth = Math.max(2, Math.round(2 * dpr))
      ctx.beginPath()
      line(sel.axis, sel.pos)
      ctx.stroke()
    }
  })
  if (!doc) return null
  return <canvas ref={ref} className="transform-overlay" />
}

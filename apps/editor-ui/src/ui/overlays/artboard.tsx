import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { addButtonPoint, artboardOf, HANDLES, handlePoint, isArtboard, SIDES } from '../../model/artboard.ts'
import { applyViewRotation } from '../../model/viewXf.ts'
import { useApp, useDoc } from '../../state/store.ts'

const REACH = 8
const ACCENT = '#3b8eea'

export function ArtboardOverlay() {
  const doc = useDoc()
  const tool = useApp((s) => s.tool)
  const draft = useApp((s) => s.artboardDraft)
  const offset = useApp((s) => s.layerOffset)
  const ref = useRef<HTMLCanvasElement>(null)
  const boards = doc ? doc.layers.filter(isArtboard) : []
  const active = !!doc && (boards.length > 0 || !!draft)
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
    applyViewRotation(ctx, doc.view, w, h)
    const s = doc.view.zoom * dpr
    const sx = (x: number) => x * s + doc.view.panX
    const sy = (y: number) => y * s + doc.view.panY
    const selected = artboardOf(doc.layers, doc.activeLayerId)?.id ?? null
    ctx.font = `${11 * dpr}px system-ui, sans-serif`
    ctx.textBaseline = 'bottom'
    for (const b of boards) {
      const moved = offset && offset.ids.includes(b.id) ? offset : null
      const r = draft?.id === b.id ? draft.rect : { ...b.artboard.rect, x: b.artboard.rect.x + (moved?.dx ?? 0), y: b.artboard.rect.y + (moved?.dy ?? 0) }
      const mine = tool === 'artboard' && b.id === selected
      ctx.fillStyle = mine ? ACCENT : 'rgba(200, 200, 200, 0.95)'
      ctx.fillText(b.name, sx(r.x), sy(r.y) - 4 * dpr)
      ctx.strokeStyle = mine ? ACCENT : 'rgba(128, 128, 128, 0.6)'
      ctx.lineWidth = (mine ? 1.5 : 1) * dpr
      ctx.strokeRect(sx(r.x), sy(r.y), r.w * s, r.h * s)
      if (!mine) continue
      const hs = 7 * dpr
      ctx.fillStyle = '#ffffff'
      ctx.strokeStyle = ACCENT
      ctx.lineWidth = dpr
      for (const hd of HANDLES) {
        const [hx, hy] = handlePoint(r, hd)
        ctx.fillRect(sx(hx) - hs / 2, sy(hy) - hs / 2, hs, hs)
        ctx.strokeRect(sx(hx) - hs / 2, sy(hy) - hs / 2, hs, hs)
      }
      if (draft || moved) continue
      const reach = (REACH * 3) / doc.view.zoom
      const radius = REACH * 1.2 * dpr
      for (const side of SIDES) {
        const [px, py] = addButtonPoint(r, side, reach)
        const cx = sx(px)
        const cy = sy(py)
        ctx.beginPath()
        ctx.arc(cx, cy, radius, 0, Math.PI * 2)
        ctx.fillStyle = 'rgba(40, 40, 40, 0.85)'
        ctx.fill()
        ctx.strokeStyle = ACCENT
        ctx.stroke()
        ctx.beginPath()
        ctx.moveTo(cx - radius * 0.5, cy)
        ctx.lineTo(cx + radius * 0.5, cy)
        ctx.moveTo(cx, cy - radius * 0.5)
        ctx.lineTo(cx, cy + radius * 0.5)
        ctx.strokeStyle = '#ffffff'
        ctx.lineWidth = 1.5 * dpr
        ctx.stroke()
        ctx.lineWidth = dpr
      }
    }
    if (draft && draft.id === null) {
      ctx.setLineDash([4 * dpr, 3 * dpr])
      ctx.strokeStyle = ACCENT
      ctx.lineWidth = 1.5 * dpr
      ctx.strokeRect(sx(draft.rect.x), sy(draft.rect.y), draft.rect.w * s, draft.rect.h * s)
      ctx.setLineDash([])
    }
  })
  if (!active) return null
  return <canvas ref={ref} className="transform-overlay" />
}

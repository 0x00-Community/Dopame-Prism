import { applyViewRotation, docToScreen, screenToDoc } from '../../model/viewXf.ts'
import { useEffect, useRef, type PointerEvent as ReactPointerEvent } from 'react'
import { viewport } from '../../actions/index.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { SYMMETRY_TOOLS, symmetryGuide } from '../../paint/symmetry.ts'

export function SymmetryOverlay() {
  const doc = useDoc()
  const symmetry = useApp((s) => s.symmetry)
  const tool = useApp((s) => s.tool)
  const ref = useRef<HTMLCanvasElement>(null)
  const shown = !!doc && symmetry.mode !== 'off' && SYMMETRY_TOOLS.includes(tool)
  const guide = doc && shown ? symmetryGuide(symmetry, doc.snapshot.width, doc.snapshot.height) : null
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !doc || !guide) return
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
    const sx = (x: number) => x * scale + doc.view.panX
    const sy = (y: number) => y * scale + doc.view.panY
    const W = doc.snapshot.width
    const H = doc.snapshot.height
    const reach = W + H
    const [cx, cy] = guide.center
    ctx.save()
    ctx.beginPath()
    ctx.rect(sx(0), sy(0), W * scale, H * scale)
    ctx.clip()
    ctx.beginPath()
    for (const deg of guide.lines) {
      const t = (deg * Math.PI) / 180
      ctx.moveTo(sx(cx - Math.cos(t) * reach), sy(cy - Math.sin(t) * reach))
      ctx.lineTo(sx(cx + Math.cos(t) * reach), sy(cy + Math.sin(t) * reach))
    }
    for (const deg of guide.rays) {
      const t = (deg * Math.PI) / 180
      ctx.moveTo(sx(cx), sy(cy))
      ctx.lineTo(sx(cx + Math.cos(t) * reach), sy(cy + Math.sin(t) * reach))
    }
    ctx.lineWidth = 3 * dpr
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.55)'
    ctx.stroke()
    ctx.lineWidth = dpr
    ctx.strokeStyle = '#2f80ed'
    ctx.stroke()
    ctx.restore()
  })
  if (!doc || !guide) return null
  const dpr = viewport.dpr
  const [hx, hy] = docToScreen(doc.view, dpr, viewport.width * dpr, viewport.height * dpr, guide.center[0], guide.center[1])
  const drag = (e: ReactPointerEvent<HTMLDivElement>) => {
    e.preventDefault()
    e.stopPropagation()
    const handle = e.currentTarget
    handle.setPointerCapture(e.pointerId)
    const move = (ev: PointerEvent) => {
      const box = ref.current?.getBoundingClientRect()
      if (!box) return
      const [x, y] = screenToDoc(doc.view, dpr, viewport.width * dpr, viewport.height * dpr, (ev.clientX - box.left) * dpr, (ev.clientY - box.top) * dpr)
      const snap = (v: number, size: number) => (ev.shiftKey ? v : Math.abs(v - size / 2) * doc.view.zoom < 6 ? size / 2 : v)
      store.set((s) => ({
        symmetry: { ...s.symmetry, cx: snap(x, doc.snapshot.width) / doc.snapshot.width, cy: snap(y, doc.snapshot.height) / doc.snapshot.height },
      }))
    }
    const up = () => {
      handle.removeEventListener('pointermove', move)
      handle.removeEventListener('pointerup', up)
      handle.removeEventListener('pointercancel', up)
    }
    handle.addEventListener('pointermove', move)
    handle.addEventListener('pointerup', up)
    handle.addEventListener('pointercancel', up)
  }
  return (
    <>
      <canvas ref={ref} className="transform-overlay" />
      <div
        className="symmetry-center"
        style={{ left: hx / dpr, top: hy / dpr }}
        title="Drag to move the symmetry center (snaps to the canvas center; Shift turns snapping off)"
        onPointerDown={drag}
      />
    </>
  )
}

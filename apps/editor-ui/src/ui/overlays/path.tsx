import { applyViewRotation } from '../../model/viewXf.ts'
import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { flatten, pathOf } from '../../model/paths.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { extraShown } from '../../state/extras.ts'
import type { PathAnchor, Subpath } from '../../model/types.ts'

const LINE = '#2d7ff9'

export function PathOverlay() {
  const doc = useDoc()
  const activePath = useApp((s) => s.activePath)
  const open = useApp((s) => s.penSubpath)
  const drag = useApp((s) => s.penDrag)
  const preview = useApp((s) => s.pathPreview)
  const selected = useApp((s) => s.pathAnchor)
  const tool = useApp((s) => s.tool)
  const layerOffset = useApp((s) => s.layerOffset)
  const shown = useApp((s) => extraShown(s, 'targetPath'))
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas) return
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
    const path = doc ? pathOf(doc.snapshot.paths, activePath, doc.activeLayerId) : null
    if (!doc || !shown || (!path && !drag)) return
    const scale = doc.view.zoom * dpr
    const moving = path?.vector_mask && layerOffset?.ids.includes(path.vector_mask) ? layerOffset : null
    const ox = moving ? moving.dx : 0
    const oy = moving ? moving.dy : 0
    const sx = (x: number) => (x + ox) * scale + doc.view.panX
    const sy = (y: number) => (y + oy) * scale + doc.view.panY
    const subpaths: Subpath[] = [...(preview ?? path?.subpaths ?? [])]
    const lastOpen = open !== null ? subpaths[open] : undefined
    let pending: Subpath | null = null
    if (drag) {
      const anchor: PathAnchor = [drag.x, drag.y, 2 * drag.x - drag.hx, 2 * drag.y - drag.hy, drag.hx, drag.hy]
      const prev = lastOpen && !lastOpen.closed ? lastOpen.anchors[lastOpen.anchors.length - 1] : undefined
      pending = { closed: false, anchors: prev ? [prev, anchor] : [anchor] }
    }
    ctx.lineWidth = dpr
    ctx.strokeStyle = LINE
    for (const line of flatten(pending ? [...subpaths, pending] : subpaths)) {
      ctx.beginPath()
      for (let i = 0; i + 1 < line.length; i += 2) {
        if (i === 0) ctx.moveTo(sx(line[i]!), sy(line[i + 1]!))
        else ctx.lineTo(sx(line[i]!), sy(line[i + 1]!))
      }
      ctx.stroke()
    }
    const size = 3.5 * dpr
    const square = (a: PathAnchor, filled: boolean) => {
      const x = Math.round(sx(a[0]))
      const y = Math.round(sy(a[1]))
      ctx.fillStyle = filled ? LINE : '#ffffff'
      ctx.fillRect(x - size, y - size, 2 * size, 2 * size)
      ctx.strokeRect(x - size + 0.5, y - size + 0.5, 2 * size - 1, 2 * size - 1)
    }
    const handles = (a: PathAnchor) => {
      for (const [hx, hy] of [
        [a[2], a[3]],
        [a[4], a[5]],
      ] as const) {
        if (hx === a[0] && hy === a[1]) continue
        ctx.beginPath()
        ctx.moveTo(sx(a[0]), sy(a[1]))
        ctx.lineTo(sx(hx), sy(hy))
        ctx.stroke()
        ctx.beginPath()
        ctx.arc(sx(hx), sy(hy), 2.5 * dpr, 0, Math.PI * 2)
        ctx.fillStyle = LINE
        ctx.fill()
      }
    }
    for (const sp of subpaths) for (const a of sp.anchors) square(a, false)
    const sel = (tool === 'directSelect' || tool === 'convertPoint') && selected ? subpaths[selected.subpath]?.anchors[selected.index] : undefined
    if (sel) {
      handles(sel)
      square(sel, true)
    }
    if ((tool === 'pen' || tool === 'curvaturePen') && lastOpen && !lastOpen.closed) {
      const last = lastOpen.anchors[lastOpen.anchors.length - 1]!
      handles(last)
      square(last, true)
    }
    if (pending) {
      const a = pending.anchors[pending.anchors.length - 1]!
      handles(a)
      square(a, true)
    }
  })
  return <canvas ref={ref} className="transform-overlay" />
}

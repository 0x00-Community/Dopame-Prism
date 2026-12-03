import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { anchors, curve, shownHandles, uniformBreaks } from '../../model/geometry/warp.ts'
import { bendHandle } from '../../model/geometry/warpFit.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'
import { docToOverlay } from './overlayFrame.ts'

export function WarpOverlay() {
  const doc = useDoc()
  const warp = useApp((s) => s.warp)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc || !warp) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr } = frame
    const toScreen = docToOverlay(doc.view, dpr)
    const mesh = warp.mesh
    const custom = warp.style.style === 'none'
    const at = (k: number) => toScreen(mesh.points[k * 2]!, mesh.points[k * 2 + 1]!)
    const line = (path: Array<[number, number]>) => {
      ctx.beginPath()
      path.forEach(([x, y], i) => {
        const [sx, sy] = toScreen(x, y)
        if (i === 0) ctx.moveTo(sx, sy)
        else ctx.lineTo(sx, sy)
      })
      ctx.stroke()
    }
    const single = warp.cols === 1 && warp.rows === 1
    const us = custom ? mesh.us : uniformBreaks(warp.cols)
    const vs = custom ? mesh.vs : uniformBreaks(warp.rows)
    ctx.lineWidth = dpr
    ctx.strokeStyle = 'rgba(45,123,229,0.7)'
    for (const t of single ? [1 / 3, 2 / 3] : us.slice(1, -1)) line(curve(mesh, 'u', t))
    for (const t of single ? [1 / 3, 2 / 3] : vs.slice(1, -1)) line(curve(mesh, 'v', t))
    ctx.strokeStyle = '#2d7be5'
    for (const t of [0, 1]) {
      line(curve(mesh, 'u', t))
      line(curve(mesh, 'v', t))
    }
    const size = 7 * dpr
    if (!custom) {
      const [x, y] = toScreen(...bendHandle(mesh, warp.style))
      ctx.fillStyle = '#2d7be5'
      ctx.fillRect(x - size / 2, y - size / 2, size, size)
      ctx.strokeStyle = '#ffffff'
      ctx.strokeRect(x - size / 2, y - size / 2, size, size)
      return
    }
    for (const [h, a] of shownHandles(mesh, warp.selected)) {
      const [ax, ay] = at(a)
      const [bx, by] = at(h)
      ctx.beginPath()
      ctx.moveTo(ax, ay)
      ctx.lineTo(bx, by)
      ctx.stroke()
      ctx.fillStyle = '#ffffff'
      ctx.beginPath()
      ctx.arc(bx, by, 3.5 * dpr, 0, Math.PI * 2)
      ctx.fill()
      ctx.stroke()
    }
    for (const c of anchors(mesh)) {
      const [x, y] = at(c)
      ctx.fillStyle = c === warp.selected ? '#2d7be5' : '#ffffff'
      ctx.fillRect(x - size / 2, y - size / 2, size, size)
      ctx.strokeRect(x - size / 2, y - size / 2, size, size)
    }
  })
  if (!doc || !warp) return null
  return <canvas ref={ref} className="transform-overlay" />
}

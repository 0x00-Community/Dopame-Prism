import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { CORNERS, TANGENTS, curve } from '../../model/geometry/warp.ts'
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
    const pts = warp.points
    const at = (k: number) => toScreen(pts[k * 2]!, pts[k * 2 + 1]!)
    const line = (path: Array<[number, number]>) => {
      ctx.beginPath()
      path.forEach(([x, y], i) => {
        const [sx, sy] = toScreen(x, y)
        if (i === 0) ctx.moveTo(sx, sy)
        else ctx.lineTo(sx, sy)
      })
      ctx.stroke()
    }
    ctx.lineWidth = dpr
    ctx.strokeStyle = 'rgba(45,123,229,0.7)'
    for (const t of [1 / 3, 2 / 3]) {
      line(curve(pts, 'u', t))
      line(curve(pts, 'v', t))
    }
    ctx.strokeStyle = '#2d7be5'
    for (const t of [0, 1]) {
      line(curve(pts, 'u', t))
      line(curve(pts, 'v', t))
    }
    for (const [t, c] of TANGENTS) {
      const [ax, ay] = at(c)
      const [bx, by] = at(t)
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
    const size = 7 * dpr
    for (const c of CORNERS) {
      const [x, y] = at(c)
      ctx.fillStyle = '#ffffff'
      ctx.fillRect(x - size / 2, y - size / 2, size, size)
      ctx.strokeRect(x - size / 2, y - size / 2, size, size)
    }
  })
  if (!doc || !warp) return null
  return <canvas ref={ref} className="transform-overlay" />
}

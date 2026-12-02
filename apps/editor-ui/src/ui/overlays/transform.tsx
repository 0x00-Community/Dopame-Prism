import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { centre, corners, forward, apply, HANDLES, handlePoint } from '../../model/geometry/affine.ts'
import { quadCentre, quadHandle } from '../../model/geometry/projective.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'
import { docToOverlay } from './overlayFrame.ts'

export function TransformOverlay() {
  const doc = useDoc()
  const transform = useApp((s) => s.transform)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc || !transform) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr } = frame
    const toScreen = docToOverlay(doc.view, dpr)
    const quad = transform.quad
    const pts = (quad ?? corners(transform)).map(([x, y]) => toScreen(x, y))
    ctx.lineWidth = dpr
    ctx.strokeStyle = '#2d7be5'
    ctx.beginPath()
    pts.forEach(([x, y], i) => (i === 0 ? ctx.moveTo(x, y) : ctx.lineTo(x, y)))
    ctx.closePath()
    ctx.stroke()
    const size = 7 * dpr
    for (const handle of HANDLES) {
      const [hx, hy] = toScreen(...(quad ? quadHandle(quad, handle) : handlePoint(transform, handle)))
      ctx.fillStyle = '#ffffff'
      ctx.fillRect(hx - size / 2, hy - size / 2, size, size)
      ctx.strokeRect(hx - size / 2, hy - size / 2, size, size)
    }
    const [cx, cy] = toScreen(...(quad ? quadCentre(quad) : apply(forward(transform), ...centre(transform))))
    ctx.beginPath()
    ctx.arc(cx, cy, 4 * dpr, 0, Math.PI * 2)
    ctx.stroke()
    ctx.beginPath()
    ctx.moveTo(cx - 6 * dpr, cy)
    ctx.lineTo(cx + 6 * dpr, cy)
    ctx.moveTo(cx, cy - 6 * dpr)
    ctx.lineTo(cx, cy + 6 * dpr)
    ctx.stroke()
  })
  if (!doc || !transform) return null
  return <canvas ref={ref} className="transform-overlay" />
}

import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'

const GRID = 3

export function PerspectiveWarpOverlay() {
  const doc = useDoc()
  const persp = useApp((s) => s.perspWarp)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc || !persp) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr } = frame
    const scale = doc.view.zoom * dpr
    const sx = (x: number) => x * scale + doc.view.panX
    const sy = (y: number) => y * scale + doc.view.panY
    const lerp = (q: readonly number[], u: number, v: number): [number, number] => {
      const top = [q[0]! + (q[2]! - q[0]!) * u, q[1]! + (q[3]! - q[1]!) * u]
      const bottom = [q[6]! + (q[4]! - q[6]!) * u, q[7]! + (q[5]! - q[7]!) * u]
      return [sx(top[0]! + (bottom[0]! - top[0]!) * v), sy(top[1]! + (bottom[1]! - top[1]!) * v)]
    }
    for (const plane of persp.planes) {
      const q = persp.mode === 'warp' ? plane.dst : plane.src
      ctx.lineWidth = dpr
      ctx.strokeStyle = 'rgba(47, 128, 237, 0.55)'
      ctx.beginPath()
      for (let k = 1; k < GRID; k++) {
        ctx.moveTo(...lerp(q, k / GRID, 0))
        ctx.lineTo(...lerp(q, k / GRID, 1))
        ctx.moveTo(...lerp(q, 0, k / GRID))
        ctx.lineTo(...lerp(q, 1, k / GRID))
      }
      ctx.stroke()
      ctx.strokeStyle = '#2f80ed'
      ctx.lineWidth = 1.5 * dpr
      ctx.beginPath()
      for (let c = 0; c <= 4; c++) {
        const x = sx(q[(2 * c) % 8]!)
        const y = sy(q[(2 * c + 1) % 8]!)
        if (c === 0) ctx.moveTo(x, y)
        else ctx.lineTo(x, y)
      }
      ctx.stroke()
      const size = 4 * dpr
      for (let c = 0; c < 4; c++) {
        const x = sx(q[2 * c]!)
        const y = sy(q[2 * c + 1]!)
        ctx.fillStyle = '#ffffff'
        ctx.fillRect(x - size, y - size, size * 2, size * 2)
        ctx.strokeRect(x - size, y - size, size * 2, size * 2)
      }
    }
  })
  if (!doc || !persp) return null
  return <canvas ref={ref} className="transform-overlay" />
}

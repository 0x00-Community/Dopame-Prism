import { useRef } from 'react'
import { useApp, useDoc } from '../../state/store.ts'
import { forwardPoint } from '../../model/geometry/puppet.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'
import { docToOverlay } from './overlayFrame.ts'

const MESH = 16

export function PuppetOverlay() {
  const doc = useDoc()
  const puppet = useApp((s) => s.puppet)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc || !puppet) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr, w, h } = frame
    const zoom = doc.view.zoom
    const toScreen = docToOverlay(doc.view, dpr)
    const layer = doc.layers.find((n) => n.id === puppet.layerId)
    const b = layer?.bounds ?? { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }
    const pins = puppet.pins
    const map = (x: number, y: number) => toScreen(...(pins.length ? forwardPoint(pins, x, y) : ([x, y] as [number, number])))
    ctx.lineWidth = dpr * 0.75
    ctx.strokeStyle = 'rgba(160,160,160,0.75)'
    for (let a = 0; a <= MESH; a++) {
      ctx.beginPath()
      for (let k = 0; k <= MESH * 2; k++) {
        const [sx, sy] = map(b.x + (b.w * a) / MESH, b.y + (b.h * k) / (MESH * 2))
        if (k === 0) ctx.moveTo(sx, sy)
        else ctx.lineTo(sx, sy)
      }
      ctx.stroke()
      ctx.beginPath()
      for (let k = 0; k <= MESH * 2; k++) {
        const [sx, sy] = map(b.x + (b.w * k) / (MESH * 2), b.y + (b.h * a) / MESH)
        if (k === 0) ctx.moveTo(sx, sy)
        else ctx.lineTo(sx, sy)
      }
      ctx.stroke()
    }
    pins.forEach((pin, i) => {
      const [sx, sy] = toScreen(pin.x, pin.y)
      ctx.fillStyle = i === puppet.selected ? '#ffd400' : '#ffffff'
      ctx.strokeStyle = 'rgba(0,0,0,0.8)'
      ctx.lineWidth = dpr
      ctx.beginPath()
      ctx.arc(sx, sy, 5 * dpr, 0, Math.PI * 2)
      ctx.fill()
      ctx.stroke()
      ctx.fillStyle = '#000000'
      ctx.beginPath()
      ctx.arc(sx, sy, 1.5 * dpr, 0, Math.PI * 2)
      ctx.fill()
    })
  })
  if (!doc || !puppet) return null
  return <canvas ref={ref} className="transform-overlay" />
}

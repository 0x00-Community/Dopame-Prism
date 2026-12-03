import { useRef } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { pinAngle } from '../../model/geometry/puppetMesh.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'
import { docToOverlay } from './overlayFrame.ts'

export const PIN_RING = 28

export function PuppetOverlay() {
  const doc = useDoc()
  const puppet = useApp((s) => s.puppet)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    if (!doc || !puppet) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr } = frame
    const toScreen = docToOverlay(doc.view, dpr)
    const def = actions.puppetDeformed(puppet)
    if (def && puppet.showMesh) {
      ctx.lineWidth = dpr * 0.75
      ctx.strokeStyle = 'rgba(150,150,150,0.8)'
      ctx.beginPath()
      const t = def.mesh.tris
      for (let k = 0; k < t.length; k += 3) {
        for (let e = 0; e < 3; e++) {
          const [ax, ay] = toScreen(def.x[t[k + e]!]!, def.y[t[k + e]!]!)
          if (e === 0) ctx.moveTo(ax, ay)
          else ctx.lineTo(ax, ay)
        }
        ctx.closePath()
      }
      ctx.stroke()
    }
    puppet.pins.forEach((pin, i) => {
      const [sx, sy] = toScreen(pin.x, pin.y)
      const selected = i === puppet.selected
      if (selected && def) {
        const a = pinAngle(def.mesh, def, pin)
        ctx.strokeStyle = pin.angle === undefined ? 'rgba(255,255,255,0.7)' : '#ffd400'
        ctx.lineWidth = dpr
        ctx.beginPath()
        ctx.arc(sx, sy, PIN_RING * dpr, 0, Math.PI * 2)
        ctx.stroke()
        ctx.beginPath()
        ctx.moveTo(sx, sy)
        ctx.lineTo(sx + Math.cos(a) * PIN_RING * dpr, sy + Math.sin(a) * PIN_RING * dpr)
        ctx.stroke()
      }
      ctx.fillStyle = selected ? '#ffd400' : '#ffffff'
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

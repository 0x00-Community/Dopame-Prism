import { useRef } from 'react'
import { extraShown } from '../../state/extras.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'

export function AnnotationOverlay() {
  const doc = useDoc()
  const showNotes = useApp((s) => extraShown(s, 'notes'))
  const showCount = useApp((s) => extraShown(s, 'count'))
  const selected = useApp((s) => s.noteSelected)
  const active = useApp((s) => s.countGroup)
  const ref = useRef<HTMLCanvasElement>(null)
  const notes = doc?.snapshot.annotations?.notes ?? []
  const counts = doc?.snapshot.annotations?.counts ?? []
  useOverlayCanvas(ref, (begin) => {
    if (!doc) return
    const frame = begin(doc.view)
    if (!frame) return
    const { ctx, dpr } = frame
    const scale = doc.view.zoom * dpr
    const sx = (x: number) => x * scale + doc.view.panX
    const sy = (y: number) => y * scale + doc.view.panY
    if (showCount) {
      counts.forEach((g, gi) => {
        if (g.visible === false) return
        const c = g.color ?? [230, 40, 40]
        ctx.fillStyle = `rgb(${c[0]},${c[1]},${c[2]})`
        ctx.font = `${11 * dpr}px sans-serif`
        g.points.forEach(([x, y], i) => {
          const px = sx(x + 0.5)
          const py = sy(y + 0.5)
          ctx.beginPath()
          ctx.arc(px, py, (gi === active ? 3 : 2.5) * dpr, 0, Math.PI * 2)
          ctx.fill()
          ctx.fillText(String(i + 1), px + 5 * dpr, py - 4 * dpr)
        })
      })
    }
    if (showNotes) {
      notes.forEach((n, i) => {
        const x = sx(n.x)
        const y = sy(n.y)
        const s = 16 * dpr
        const fold = 5 * dpr
        const c = n.color ?? [255, 214, 10]
        ctx.beginPath()
        ctx.moveTo(x, y)
        ctx.lineTo(x + s, y)
        ctx.lineTo(x + s, y + s - fold)
        ctx.lineTo(x + s - fold, y + s)
        ctx.lineTo(x, y + s)
        ctx.closePath()
        ctx.fillStyle = `rgb(${c[0]},${c[1]},${c[2]})`
        ctx.fill()
        ctx.lineWidth = (i === selected ? 2 : 1) * dpr
        ctx.strokeStyle = i === selected ? '#2f80ed' : 'rgba(0,0,0,0.6)'
        ctx.stroke()
        ctx.beginPath()
        for (let k = 0; k < 3; k++) {
          ctx.moveTo(x + 3 * dpr, y + (4 + k * 3.5) * dpr)
          ctx.lineTo(x + s - 4 * dpr, y + (4 + k * 3.5) * dpr)
        }
        ctx.lineWidth = dpr
        ctx.strokeStyle = 'rgba(0,0,0,0.45)'
        ctx.stroke()
      })
    }
  })
  if (!doc || (!notes.length && !counts.length)) return null
  return <canvas ref={ref} className="transform-overlay" />
}

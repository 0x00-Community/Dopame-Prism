import { useEffect, useRef, useState } from 'react'
import { flattenSubpath, markerAt, sampleAt, textPathSpan } from '../../model/geometry/textPath.ts'
import { knownLayout, layoutText, rememberLayout, type TextSpec } from '../../paint/text.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { extraShown } from '../../state/extras.ts'
import { useOverlayCanvas } from '../hooks/overlayCanvas.ts'

const LINE = '#2d7ff9'
const TICK = 9
const RING = 4

function useOverflow(spec: TextSpec | null, editing: boolean): boolean {
  const [known, setKnown] = useState<{ readonly key: string; readonly overflow: boolean } | null>(null)
  const key = spec ? JSON.stringify(spec) : ''
  useEffect(() => {
    if (!spec || editing) return
    const cached = knownLayout(spec)
    if (cached) {
      setKnown({ key, overflow: !!cached.overflow })
      return
    }
    let live = true
    void layoutText(spec)
      .then((r) => {
        rememberLayout(spec, r.layout)
        if (live) setKnown({ key, overflow: !!r.layout.overflow })
      })
      .catch(() => undefined)
    return () => {
      live = false
    }
  }, [key, editing])
  if (!spec) return false
  if (editing) return !!knownLayout(spec)?.overflow
  return known?.key === key && known.overflow
}

export function TypePathOverlay() {
  const doc = useDoc()
  const edit = useApp((s) => s.textEdit)
  const drag = useApp((s) => s.typePathDrag)
  const shown = useApp((s) => extraShown(s, 'targetPath'))
  const active = doc?.activeLayer
  const spec = drag?.spec ?? (edit ? (edit.spec.path ? edit.spec : null) : active?.text?.path ? active.text : null)
  const overflow = useOverflow(spec, !!edit)
  const ref = useRef<HTMLCanvasElement>(null)
  useOverlayCanvas(ref, (begin) => {
    const frame = begin(doc?.view)
    if (!frame || !doc || !spec?.path || !shown) return
    const { ctx, dpr } = frame
    const path = spec.path
    const scale = doc.view.zoom * dpr
    const sx = (x: number) => x * scale + doc.view.panX
    const sy = (y: number) => y * scale + doc.view.panY
    ctx.lineWidth = dpr
    ctx.strokeStyle = LINE
    let x1 = -Infinity
    let y1 = -Infinity
    for (const sp of path.subpaths) {
      const line = flattenSubpath(sp)
      ctx.beginPath()
      line.x.forEach((x, i) => {
        x1 = Math.max(x1, x)
        y1 = Math.max(y1, line.y[i]!)
        if (i === 0) ctx.moveTo(sx(x), sy(line.y[i]!))
        else ctx.lineTo(sx(x), sy(line.y[i]!))
      })
      if (sp.closed) ctx.closePath()
      ctx.stroke()
    }
    const plus = (x: number, y: number, r: number) => {
      ctx.beginPath()
      ctx.moveTo(x - r, y)
      ctx.lineTo(x + r, y)
      ctx.moveTo(x, y - r)
      ctx.lineTo(x, y + r)
      ctx.stroke()
    }
    if (path.mode === 'in') {
      if (!overflow) return
      const r = RING * dpr
      const x = sx(x1) - r
      const y = sy(y1) - r
      ctx.fillStyle = '#ffffff'
      ctx.fillRect(x - r, y - r, 2 * r, 2 * r)
      ctx.strokeRect(x - r + 0.5, y - r + 0.5, 2 * r - 1, 2 * r - 1)
      plus(x, y, r * 0.6)
      return
    }
    const sp = path.subpaths[0]
    if (!sp) return
    const line = flattenSubpath(sp)
    const span = textPathSpan(path, line)
    const side = path.flip ? 1 : -1
    const tick = TICK * dpr
    for (const which of ['start', 'end'] as const) {
      const m = markerAt(path, which)
      if (!m) continue
      const nx = -Math.sin(m.angle) * side
      const ny = Math.cos(m.angle) * side
      const x = sx(m.x)
      const y = sy(m.y)
      ctx.beginPath()
      ctx.moveTo(x - nx * tick * 0.4, y - ny * tick * 0.4)
      ctx.lineTo(x + nx * tick, y + ny * tick)
      ctx.stroke()
      const cx = x + nx * tick
      const cy = y + ny * tick
      if (which === (path.flip ? 'end' : 'start')) {
        const ahead = sampleAt(line, (which === 'start' ? span.from : span.to) + (path.flip ? -1 : 1))
        const dx = Math.cos(ahead.angle) * (path.flip ? -1 : 1)
        const dy = Math.sin(ahead.angle) * (path.flip ? -1 : 1)
        const r = RING * dpr
        ctx.fillStyle = LINE
        ctx.beginPath()
        ctx.moveTo(cx + dx * r, cy + dy * r)
        ctx.lineTo(cx - dy * r * 0.7, cy + dx * r * 0.7)
        ctx.lineTo(cx + dy * r * 0.7, cy - dx * r * 0.7)
        ctx.closePath()
        ctx.fill()
        continue
      }
      ctx.fillStyle = '#ffffff'
      ctx.beginPath()
      ctx.arc(cx, cy, RING * dpr, 0, Math.PI * 2)
      ctx.fill()
      ctx.stroke()
      if (overflow) plus(cx, cy, RING * dpr * 0.6)
    }
  })
  return <canvas ref={ref} className="transform-overlay" />
}

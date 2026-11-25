import { useEffect, useRef } from 'react'
import { viewport } from '../../actions/index.ts'
import { rulerSteps } from '../../actions/guides.ts'
import { useDoc } from '../../state/store.ts'
import { dragSession } from '../widgets/drag.ts'
import { trackGuide } from '../viewport/gestures/guide.ts'

export const RULER = 16

function draw(canvas: HTMLCanvasElement | null, horizontal: boolean, length: number, zoom: number, pan: number, mark: number | null): void {
  if (!canvas) return
  const dpr = viewport.dpr
  const w = Math.max(1, Math.round((horizontal ? length : RULER) * dpr))
  const h = Math.max(1, Math.round((horizontal ? RULER : length) * dpr))
  if (canvas.width !== w) canvas.width = w
  if (canvas.height !== h) canvas.height = h
  const ctx = canvas.getContext('2d')
  if (!ctx) return
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
  ctx.fillStyle = '#323232'
  ctx.fillRect(0, 0, horizontal ? length : RULER, horizontal ? RULER : length)
  ctx.fillStyle = '#9b9b9b'
  ctx.strokeStyle = '#7a7a7a'
  ctx.lineWidth = 1
  ctx.font = '9px -apple-system, system-ui, sans-serif'
  const { major: step, minor } = rulerSteps(zoom)
  const origin = pan / dpr
  const first = Math.floor(-origin / zoom / minor) * minor
  const last = (length - origin) / zoom
  ctx.beginPath()
  for (let v = first; v <= last; v += minor) {
    const at = Math.round(origin + v * zoom) + 0.5
    const major = Math.abs(v / step - Math.round(v / step)) < 1e-6
    const tick = major ? RULER : RULER * 0.3
    if (horizontal) {
      ctx.moveTo(at, RULER)
      ctx.lineTo(at, RULER - tick)
    } else {
      ctx.moveTo(RULER, at)
      ctx.lineTo(RULER - tick, at)
    }
    if (major) {
      const label = String(Math.round(v))
      if (horizontal) ctx.fillText(label, at + 2, 9)
      else {
        ctx.save()
        ctx.translate(9, at + 2)
        ctx.rotate(-Math.PI / 2)
        ctx.fillText(label, -ctx.measureText(label).width, 0)
        ctx.restore()
      }
    }
  }
  ctx.stroke()
  if (mark !== null) {
    ctx.strokeStyle = '#d8d8d8'
    ctx.beginPath()
    const at = Math.round(origin + mark * zoom) + 0.5
    if (horizontal) {
      ctx.moveTo(at, 0)
      ctx.lineTo(at, RULER)
    } else {
      ctx.moveTo(0, at)
      ctx.lineTo(RULER, at)
    }
    ctx.stroke()
  }
  ctx.fillStyle = '#1d1d1d'
  if (horizontal) ctx.fillRect(0, RULER - 1, length, 1)
  else ctx.fillRect(RULER - 1, 0, 1, length)
}

export function Rulers({ point }: { point: { x: number; y: number } | null }) {
  const doc = useDoc()
  const top = useRef<HTMLCanvasElement>(null)
  const left = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    if (!doc) return
    draw(top.current, true, viewport.width, doc.view.zoom, doc.view.panX, point?.x ?? null)
    draw(left.current, false, viewport.height, doc.view.zoom, doc.view.panY, point?.y ?? null)
  })
  if (!doc) return null
  const dragGuide = (axis: 'h' | 'v') => (e: React.PointerEvent<HTMLCanvasElement>) => {
    if (e.button !== 0) return
    const canvas = e.currentTarget.parentElement?.querySelector<HTMLCanvasElement>('.viewport-canvas')
    if (!canvas) return
    const g = trackGuide(doc, canvas, axis, null)
    dragSession(g.move, g.up)
  }
  return (
    <>
      <canvas ref={top} className="ruler top" onPointerDown={dragGuide('h')} />
      <canvas ref={left} className="ruler left" onPointerDown={dragGuide('v')} />
      <div className="ruler-corner" />
    </>
  )
}

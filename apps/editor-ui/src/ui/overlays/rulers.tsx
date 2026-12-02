import { useEffect, useRef } from 'react'
import { rulerSteps } from '../../actions/index.ts'
import { viewport } from '../../platform/viewport.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { rulerColors, type RulerColors } from '../../platform/prefs.ts'
import { dragSession } from '../widgets/drag.ts'
import { trackGuide } from '../viewport/gestures/guide.ts'
import { NOTHING_DRAWN, rulerKeys, rulerStale } from './rulerRedraw.ts'

export const RULER = 16

const LABEL_WIDTHS = new Map<string, number>()

function labelWidth(ctx: CanvasRenderingContext2D, label: string): number {
  let w = LABEL_WIDTHS.get(label)
  if (w === undefined) {
    w = ctx.measureText(label).width
    if (LABEL_WIDTHS.size > 4096) LABEL_WIDTHS.clear()
    LABEL_WIDTHS.set(label, w)
  }
  return w
}

function draw(
  canvas: HTMLCanvasElement,
  horizontal: boolean,
  length: number,
  zoom: number,
  pan: number,
  mirror: number | null,
  colors: RulerColors,
): boolean {
  const dpr = viewport.dpr
  const w = Math.max(1, Math.round((horizontal ? length : RULER) * dpr))
  const h = Math.max(1, Math.round((horizontal ? RULER : length) * dpr))
  if (canvas.width !== w) canvas.width = w
  if (canvas.height !== h) canvas.height = h
  const ctx = canvas.getContext('2d')
  if (!ctx) return false
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
  ctx.fillStyle = colors.ground
  ctx.fillRect(0, 0, horizontal ? length : RULER, horizontal ? RULER : length)
  ctx.fillStyle = colors.label
  ctx.strokeStyle = colors.tick
  ctx.lineWidth = 1
  ctx.font = '9px -apple-system, system-ui, sans-serif'
  const { major: step, minor } = rulerSteps(zoom)
  const origin = pan / dpr
  const place = (v: number) => (mirror === null ? origin + v * zoom : mirror - origin - v * zoom)
  const ends = mirror === null ? [-origin / zoom, (length - origin) / zoom] : [(mirror - origin - length) / zoom, (mirror - origin) / zoom]
  const first = Math.floor(Math.min(ends[0]!, ends[1]!) / minor) * minor
  const last = Math.max(ends[0]!, ends[1]!)
  ctx.beginPath()
  for (let v = first; v <= last; v += minor) {
    const at = Math.round(place(v)) + 0.5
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
        ctx.fillText(label, -labelWidth(ctx, label), 0)
        ctx.restore()
      }
    }
  }
  ctx.stroke()
  ctx.fillStyle = colors.edge
  if (horizontal) ctx.fillRect(0, RULER - 1, length, 1)
  else ctx.fillRect(RULER - 1, 0, 1, length)
  return true
}

export function Rulers({ point }: { point: { x: number; y: number } | null }) {
  const doc = useDoc()
  const theme = useApp((s) => s.prefs.theme)
  const top = useRef<HTMLCanvasElement>(null)
  const left = useRef<HTMLCanvasElement>(null)
  const drawn = useRef({ top: NOTHING_DRAWN, left: NOTHING_DRAWN })
  useEffect(() => {
    if (!doc) return
    const dpr = viewport.dpr
    const mirror = doc.view.flip ? Math.round(viewport.width * dpr) / dpr : null
    const keys = rulerKeys(viewport.width, viewport.height, doc.view, dpr, mirror, theme)
    const { zoom, panX, panY } = doc.view
    const t = top.current
    if (t && rulerStale(drawn.current.top, t, keys.top) && draw(t, true, viewport.width, zoom, panX, mirror, rulerColors(theme))) {
      drawn.current.top = { canvas: t, key: keys.top }
    }
    const l = left.current
    if (l && rulerStale(drawn.current.left, l, keys.left) && draw(l, false, viewport.height, zoom, panY, null, rulerColors(theme))) {
      drawn.current.left = { canvas: l, key: keys.left }
    }
  })
  if (!doc) return null
  const markAt = (v: number | undefined, pan: number) => (v === undefined ? null : Math.round(pan / viewport.dpr + v * doc.view.zoom))
  const mx0 = markAt(point?.x, doc.view.panX)
  const mx = mx0 !== null && doc.view.flip ? Math.round(Math.round(viewport.width * viewport.dpr) / viewport.dpr - mx0) : mx0
  const my = markAt(point?.y, doc.view.panY)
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
      {mx !== null ? <div className="ruler-mark top" style={{ transform: `translateX(${mx}px)` }} /> : null}
      {my !== null ? <div className="ruler-mark left" style={{ transform: `translateY(${my}px)` }} /> : null}
      <div className="ruler-corner" />
    </>
  )
}

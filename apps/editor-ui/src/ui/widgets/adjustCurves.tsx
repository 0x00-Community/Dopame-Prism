import { useEffect, useRef, useState } from 'react'
import type * as actions from '../../actions/index.ts'
import { autoClip, TONE_CHANNELS } from '../../model/adjustments.ts'
import type { Adjustment } from '../../model/types.ts'
import { Dropdown } from './widgets.tsx'
import { dragSession } from './drag.ts'
import { CHANNEL_FILL, CHANNEL_INK, PickerTools, TONE_TARGETS, binsOf, histTop, lumaOf, type AdjustControlsProps, type Point, type Rgb3, type ToneTarget } from './adjustShared.tsx'

export function curveLut(points: ReadonlyArray<readonly [number, number]>): number[] {
  const pts = [...points].sort((a, b) => a[0] - b[0])
  const n = pts.length
  const xs = pts.map((p) => p[0])
  const ys = pts.map((p) => p[1])
  const m = new Array<number>(n).fill(0)
  if (n > 2) {
    const a = new Array<number>(n).fill(0)
    const b = new Array<number>(n).fill(1)
    const c = new Array<number>(n).fill(0)
    const d = new Array<number>(n).fill(0)
    for (let i = 1; i < n - 1; i++) {
      const h0 = xs[i]! - xs[i - 1]!
      const h1 = xs[i + 1]! - xs[i]!
      a[i] = h0
      b[i] = 2 * (h0 + h1)
      c[i] = h1
      d[i] = 6 * ((ys[i + 1]! - ys[i]!) / h1 - (ys[i]! - ys[i - 1]!) / h0)
    }
    for (let i = 1; i < n; i++) {
      const w = a[i]! / b[i - 1]!
      b[i] = b[i]! - w * c[i - 1]!
      d[i] = d[i]! - w * d[i - 1]!
    }
    m[n - 1] = d[n - 1]! / b[n - 1]!
    for (let i = n - 2; i >= 0; i--) m[i] = (d[i]! - c[i]! * m[i + 1]!) / b[i]!
  }
  const lut: number[] = []
  for (let x = 0; x < 256; x++) {
    let y: number
    if (x <= xs[0]!) y = ys[0]!
    else if (x >= xs[n - 1]!) y = ys[n - 1]!
    else {
      let i = 0
      while (x > xs[i + 1]!) i++
      const h = xs[i + 1]! - xs[i]!
      const t0 = xs[i + 1]! - x
      const t1 = x - xs[i]!
      y = (m[i]! * t0 ** 3 + m[i + 1]! * t1 ** 3) / (6 * h) + (ys[i]! / h - (m[i]! * h) / 6) * t0 + (ys[i + 1]! / h - (m[i + 1]! * h) / 6) * t1
    }
    lut.push(Math.max(0, Math.min(255, Math.round(y))))
  }
  return lut
}

interface CurveOverlay {
  readonly lut: readonly number[]
  readonly ink: string
}

function CurveGraph({
  points,
  onChange,
  onCommit,
  bins,
  ink,
  fill,
  overlays,
}: {
  points: ReadonlyArray<readonly [number, number]>
  onChange: (p: Point[]) => void
  onCommit?: (p: Point[]) => void
  bins: Uint32Array | null
  ink: string
  fill: string
  overlays: readonly CurveOverlay[]
}) {
  const ref = useRef<HTMLCanvasElement>(null)
  const lut = curveLut(points)
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx) return
    canvas.width = 256
    canvas.height = 256
    ctx.fillStyle = '#1e1e1e'
    ctx.fillRect(0, 0, 256, 256)
    if (bins) {
      const top = histTop(bins)
      ctx.fillStyle = fill
      for (let i = 0; i < 256; i++) {
        const h = Math.min(256, (bins[i]! / top) * 256)
        ctx.fillRect(i, 256 - h, 1, h)
      }
    }
    ctx.strokeStyle = '#4a4a4a'
    ctx.lineWidth = 1
    for (let i = 1; i < 4; i++) {
      ctx.beginPath()
      ctx.moveTo(i * 64 + 0.5, 0)
      ctx.lineTo(i * 64 + 0.5, 256)
      ctx.moveTo(0, i * 64 + 0.5)
      ctx.lineTo(256, i * 64 + 0.5)
      ctx.stroke()
    }
    ctx.beginPath()
    ctx.moveTo(0, 256)
    ctx.lineTo(256, 0)
    ctx.stroke()
    const line = (table: readonly number[], style: string) => {
      ctx.strokeStyle = style
      ctx.beginPath()
      table.forEach((v, x) => (x === 0 ? ctx.moveTo(x + 0.5, 255.5 - v) : ctx.lineTo(x + 0.5, 255.5 - v)))
      ctx.stroke()
    }
    for (const o of overlays) line(o.lut, o.ink)
    line(lut, ink)
    ctx.fillStyle = ink
    for (const [x, y] of points) ctx.fillRect(x - 3, 255 - y - 3, 7, 7)
  })
  const toCurve = (e: { clientX: number; clientY: number }): Point => {
    const box = ref.current!.getBoundingClientRect()
    const x = ((e.clientX - box.left) / box.width) * 255
    const y = 255 - ((e.clientY - box.top) / box.height) * 255
    return [Math.round(x), Math.round(y)]
  }
  return (
    <canvas
      ref={ref}
      className="curve-graph"
      onPointerDown={(e) => {
        const [x, y] = toCurve(e)
        let list = points.map((p) => [p[0], p[1]] as Point)
        let index = list.findIndex((p) => Math.abs(p[0] - x) <= 6 && Math.abs(p[1] - y) <= 6)
        if (index < 0 && list.length < 16) {
          list.push([Math.max(0, Math.min(255, x)), Math.max(0, Math.min(255, y))])
          index = list.length - 1
          onChange(list)
        }
        const move = (ev: PointerEvent) => {
          const [mx, my] = toCurve(ev)
          const others = list.filter((_, i) => i !== index)
          if ((my < -24 || my > 279) && list.length > 2) {
            list = others
            index = -1
            onChange(list)
            return
          }
          if (index < 0) return
          const cx = Math.max(0, Math.min(255, mx))
          if (others.some((p) => p[0] === cx)) return
          list = list.map((p, i) => (i === index ? [cx, Math.max(0, Math.min(255, my))] : p))
          onChange(list)
        }
        dragSession(move, () => onCommit?.(list))
      }}
    />
  )
}

const IDENTITY_POINTS: readonly Point[] = [
  [0, 0],
  [255, 255],
]

const sortedPoints = (pts: ReadonlyArray<readonly [number, number]>): Point[] => pts.map((p) => [p[0], p[1]] as Point).sort((a, b) => a[0] - b[0])

const isIdentityCurve = (pts: readonly Point[]) => curveLut(pts).every((v, i) => v === i)

function curvePoints(adj: Adjustment, target: ToneTarget): Point[] {
  if (target === 'rgb') return sortedPoints(adj.points ?? IDENTITY_POINTS)
  const c = adj.curves?.[target]
  if (!c) return sortedPoints(IDENTITY_POINTS)
  if (c.points) return sortedPoints(c.points)
  return [0, 51, 102, 153, 204, 255].map((x) => [x, c.lut[x]!] as Point)
}

function withCurve(adj: Adjustment, target: ToneTarget, pts: Point[]): Adjustment {
  const points = adj.points ?? IDENTITY_POINTS
  const base: Adjustment = { kind: 'curves', params: {}, lut: adj.lut ?? curveLut(points), points, ...(adj.curves ? { curves: adj.curves } : {}) }
  if (target === 'rgb') return { ...base, lut: curveLut(pts), points: pts }
  const curves = { ...(adj.curves ?? {}) }
  if (isIdentityCurve(pts)) delete curves[target]
  else curves[target] = { lut: curveLut(pts), points: pts }
  const { curves: _drop, ...rest } = base
  return Object.keys(curves).length > 0 ? { ...rest, curves } : rest
}

function pickCurve(pts: readonly Point[], mode: actions.AdjustPick, v: number, grey: number): Point[] {
  if (mode === 'black') {
    const x = Math.min(v, 254)
    const rest = pts.filter((p) => p[0] > x)
    return [[x, 0], ...(rest.length > 0 ? rest : [[255, 255] as Point])]
  }
  if (mode === 'white') {
    const x = Math.max(v, 1)
    const rest = pts.filter((p) => p[0] < x)
    return [...(rest.length > 0 ? rest : [[0, 0] as Point]), [x, 255]]
  }
  if (v <= pts[0]![0] || v >= pts[pts.length - 1]![0]) return [...pts]
  const kept = pts.filter((p, i) => i === 0 || i === pts.length - 1 || Math.abs(p[0] - v) > 3)
  if (kept.length >= 16) return [...pts]
  return sortedPoints([...kept, [v, grey]])
}

export function CurvesControls({ adj, onChange, onCommit, bins }: AdjustControlsProps) {
  const [target, setTarget] = useState<ToneTarget>('rgb')
  const latest = useRef(adj)
  latest.current = adj
  const emit = (next: Adjustment, commit: boolean) => {
    latest.current = next
    onChange(next)
    if (commit) onCommit?.(next)
  }
  const points = curvePoints(adj, target)
  const overlays: CurveOverlay[] =
    target === 'rgb' ? TONE_CHANNELS.flatMap((ch) => (adj.curves?.[ch] ? [{ lut: adj.curves[ch].lut, ink: CHANNEL_INK[ch] }] : [])) : []
  const auto = () => {
    if (!bins) return
    let next = latest.current
    for (const ch of TONE_CHANNELS) {
      const [lo, hi] = autoClip(ch === 'red' ? bins.r : ch === 'green' ? bins.g : bins.b)
      next = withCurve(next, ch, hi > lo ? [[lo, 0], [hi, 255]] : [...IDENTITY_POINTS])
    }
    emit(next, true)
  }
  const pick = (mode: actions.AdjustPick, rgb: Rgb3) => {
    let next = latest.current
    const grey = lumaOf(rgb)
    TONE_CHANNELS.forEach((ch, i) => {
      next = withCurve(next, ch, pickCurve(curvePoints(next, ch), mode, rgb[i]!, grey))
    })
    emit(next, true)
  }
  return (
    <>
      <div className="tone-channel">
        <span>Channel:</span>
        <Dropdown<ToneTarget> value={target} options={TONE_TARGETS} width={110} onChange={setTarget} />
        <button title="Enhance per-channel contrast" disabled={!bins} onPointerUp={auto}>
          Auto
        </button>
      </div>
      <CurveGraph
        points={points}
        onChange={(p) => emit(withCurve(latest.current, target, p), false)}
        onCommit={(p) => emit(withCurve(latest.current, target, p), true)}
        bins={binsOf(bins, target)}
        ink={target === 'rgb' ? '#e8e8e8' : CHANNEL_INK[target]}
        fill={target === 'rgb' ? '#3c3c3c' : CHANNEL_FILL[target]}
        overlays={overlays}
      />
      <PickerTools onPick={pick} />
      <span className="muted curves-hint">Click to add a point, drag to move it, drag it off the graph to delete it.</span>
    </>
  )
}

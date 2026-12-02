import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import {
  autoClip,
  HUE_RANGE_DEFAULTS,
  HUE_RANGES,
  hueRangeWeight,
  levelsParams,
  levelsRecord,
  RANGE_ENDS,
  rangeBounds,
  TINT_DEFAULT,
  TONE_CHANNELS,
  type HueRangeName,
  type LevelsRecord,
} from '../../model/adjustments.ts'
import { hsvToRgb, rgbToHsv } from '../../model/color.ts'
import { flip, gradientSwatch, resolveGradient } from '../../model/gradient.ts'
import { useApp } from '../../state/store.ts'
import type { Adjustment, ToneChannel, WireColorStop } from '../../model/types.ts'
import { GradientEditor } from '../dialogs/edit/gradientEditor.tsx'
import { Check, Dropdown, Field, Icon, ImageCanvas, NumberField, Slider } from './widgets.tsx'
import { dragSession } from './drag.ts'

export interface AdjustControlsProps {
  readonly adj: Adjustment
  readonly onChange: (adj: Adjustment) => void
  readonly onCommit?: (adj: Adjustment) => void
  readonly bins: actions.ChannelBins | null
  readonly width?: number
}

type ToneTarget = 'rgb' | ToneChannel
type Rgb3 = readonly [number, number, number]
type Point = [number, number]

const TONE_TARGETS: ReadonlyArray<{ id: ToneTarget; label: string }> = [
  { id: 'rgb', label: 'RGB' },
  { id: 'red', label: 'Red' },
  { id: 'green', label: 'Green' },
  { id: 'blue', label: 'Blue' },
]

const CHANNEL_INK: Readonly<Record<ToneChannel, string>> = { red: '#e0574f', green: '#4fc45a', blue: '#5288f2' }
const CHANNEL_FILL: Readonly<Record<ToneChannel, string>> = { red: '#6a3431', green: '#2f5a33', blue: '#30466e' }

const binsOf = (bins: actions.ChannelBins | null, target: ToneTarget): Uint32Array | null =>
  !bins ? null : target === 'rgb' ? bins.l : target === 'red' ? bins.r : target === 'green' ? bins.g : bins.b

function histTop(bins: Uint32Array): number {
  const inner = [...bins.subarray(1, 255)].sort((a, b) => a - b)
  return Math.max(1, inner[Math.floor(inner.length * 0.995)] ?? 1)
}

const lumaOf = (c: Rgb3) => Math.round(0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2])

export function Histogram({ bins, marks, fill }: { bins: Uint32Array | null; marks?: readonly number[]; fill?: string }) {
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx) return
    canvas.width = 256
    canvas.height = 100
    ctx.clearRect(0, 0, 256, 100)
    if (bins) {
      const top = histTop(bins)
      ctx.fillStyle = fill ?? '#c8c8c8'
      for (let i = 0; i < 256; i++) {
        const h = Math.min(100, (bins[i]! / top) * 100)
        ctx.fillRect(i, 100 - h, 1, h)
      }
    }
    ctx.fillStyle = '#e8a33a'
    for (const m of marks ?? []) ctx.fillRect(Math.round(m), 0, 1, 100)
  })
  return <canvas ref={ref} className="histogram" />
}

function TriangleSlider({
  values,
  onDrag,
  onEnd,
  gradient,
}: {
  values: readonly number[]
  onDrag: (index: number, value: number) => void
  onEnd: () => void
  gradient?: boolean
}) {
  const ref = useRef<HTMLDivElement>(null)
  const shades = values.length === 3 ? ['black', 'gray', 'white'] : ['black', 'white']
  return (
    <div className={gradient ? 'tri-slider gradient' : 'tri-slider'} ref={ref}>
      {values.map((v, i) => (
        <span
          key={i}
          className={`tri ${shades[i]}`}
          style={{ left: `${(v / 255) * 100}%` }}
          onPointerDown={(e) => {
            e.preventDefault()
            const box = ref.current!.getBoundingClientRect()
            const at = (x: number) => Math.round(Math.min(255, Math.max(0, ((x - box.left) / box.width) * 255)))
            dragSession(
              (ev) => onDrag(i, at(ev.clientX)),
              () => onEnd(),
            )
          }}
        />
      ))}
    </div>
  )
}

const PICKS = [
  { id: 'black', title: 'Sample in image to set black point' },
  { id: 'gray', title: 'Sample in image to set gray point' },
  { id: 'white', title: 'Sample in image to set white point' },
] as const

function PickerTools({ onPick }: { onPick: (mode: actions.AdjustPick, rgb: Rgb3) => void }) {
  const active = useApp((s) => s.adjustPick)
  const handler = useRef(onPick)
  handler.current = onPick
  useEffect(() => () => actions.armAdjustPick(null), [])
  return (
    <div className="picker-tools">
      {PICKS.map((p) => (
        <button
          key={p.id}
          className={active === p.id ? 'picker on' : 'picker'}
          title={p.title}
          aria-label={p.title}
          aria-pressed={active === p.id}
          onPointerUp={() => actions.armAdjustPick(active === p.id ? null : p.id, (mode, rgb) => handler.current(mode, rgb))}
        >
          <Icon name="eyedropper" size={14} />
          <span className={`picker-ink ${p.id}`} />
        </button>
      ))}
    </div>
  )
}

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

function CurvesControls({ adj, onChange, onCommit, bins }: AdjustControlsProps) {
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

function LevelsControls({ adj, onChange, onCommit, bins }: AdjustControlsProps) {
  const [target, setTarget] = useState<ToneTarget>('rgb')
  const channel = target === 'rgb' ? null : target
  const latest = useRef(adj)
  latest.current = adj
  const emitParams = (params: Record<string, number>, commit: boolean) => {
    const next: Adjustment = { kind: 'levels', params }
    latest.current = next
    onChange(next)
    if (commit) onCommit?.(next)
  }
  const current = () => levelsRecord(latest.current.params, channel)
  const update = (rec: LevelsRecord, commit = false) =>
    emitParams(levelsParams(latest.current.params, channel, { ...rec, in_white: Math.max(rec.in_black + 2, rec.in_white) }), commit)
  const commit = () => onCommit?.(latest.current)
  const rec = levelsRecord(adj.params, channel)
  const mid = rec.in_black + (rec.in_white - rec.in_black) * Math.pow(0.5, rec.gamma)
  const dragInput = (i: number, v: number) => {
    const t = current()
    if (i === 0) update({ ...t, in_black: Math.min(v, t.in_white - 2) })
    else if (i === 2) update({ ...t, in_white: Math.max(v, t.in_black + 2) })
    else {
      const ratio = Math.min(0.99, Math.max(0.01, (v - t.in_black) / Math.max(1, t.in_white - t.in_black)))
      update({ ...t, gamma: Math.round(Math.min(9.99, Math.max(0.1, Math.log(ratio) / Math.log(0.5))) * 100) / 100 })
    }
  }
  const dragOutput = (i: number, v: number) => update(i === 0 ? { ...current(), out_black: v } : { ...current(), out_white: v })
  const box = (key: keyof LevelsRecord, min: number, max: number, step = 1) => (
    <NumberField key={`${target}-${key}`} className="" value={rec[key]} min={min} max={max} step={step} live scrub={false} onChange={(v) => update({ ...current(), [key]: v })} onCommit={commit} />
  )
  const auto = () => {
    if (!bins) return
    let params: Record<string, number> = { ...latest.current.params }
    for (const ch of TONE_CHANNELS) {
      const [lo, hi] = autoClip(ch === 'red' ? bins.r : ch === 'green' ? bins.g : bins.b)
      const r = levelsRecord(params, ch)
      params = levelsParams(params, ch, { ...r, in_black: Math.min(lo, 253), in_white: Math.max(hi, Math.min(lo, 253) + 2) })
    }
    emitParams(params, true)
  }
  const pick = (mode: actions.AdjustPick, rgb: Rgb3) => {
    let params: Record<string, number> = { ...latest.current.params }
    const grey = lumaOf(rgb)
    TONE_CHANNELS.forEach((ch, i) => {
      const r = levelsRecord(params, ch)
      const v = rgb[i]!
      let next = r
      if (mode === 'black') next = { ...r, in_black: Math.max(0, Math.min(v, r.in_white - 2)) }
      else if (mode === 'white') next = { ...r, in_white: Math.min(255, Math.max(v, r.in_black + 2)) }
      else {
        const x = Math.min(0.99, Math.max(0.01, (v - r.in_black) / (r.in_white - r.in_black)))
        const y = Math.min(0.99, Math.max(0.01, (grey - r.out_black) / Math.max(1, r.out_white - r.out_black)))
        next = { ...r, gamma: Math.round(Math.min(9.99, Math.max(0.1, Math.log(x) / Math.log(y))) * 100) / 100 }
      }
      params = levelsParams(params, ch, next)
    })
    emitParams(params, true)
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
      <span className="muted">Input Levels:</span>
      <Histogram bins={binsOf(bins, target)} marks={[rec.in_black, mid, rec.in_white]} {...(channel ? { fill: CHANNEL_INK[channel] } : {})} />
      <TriangleSlider values={[rec.in_black, mid, rec.in_white]} onDrag={dragInput} onEnd={commit} />
      <div className="levels-row">
        {box('in_black', 0, 253)}
        {box('gamma', 0.1, 9.99, 0.01)}
        {box('in_white', 2, 255)}
      </div>
      <span className="muted">Output Levels:</span>
      <TriangleSlider values={[rec.out_black, rec.out_white]} onDrag={dragOutput} onEnd={commit} gradient />
      <div className="levels-row">
        {box('out_black', 0, 255)}
        {box('out_white', 0, 255)}
      </div>
      <PickerTools onPick={pick} />
    </>
  )
}

const HUE_EDIT: ReadonlyArray<{ id: 'master' | HueRangeName; label: string }> = [
  { id: 'master', label: 'Master' },
  { id: 'reds', label: 'Reds' },
  { id: 'yellows', label: 'Yellows' },
  { id: 'greens', label: 'Greens' },
  { id: 'cyans', label: 'Cyans' },
  { id: 'blues', label: 'Blues' },
  { id: 'magentas', label: 'Magentas' },
]

const wrapDeg = (v: number) => ((Math.round(v) % 360) + 360) % 360

function hslRgb(h: number, s: number, l: number): [number, number, number] {
  const a = s * Math.min(l, 1 - l)
  const f = (n: number) => {
    const k = (n + h / 30) % 12
    return l - a * Math.max(-1, Math.min(k - 3, 9 - k, 1))
  }
  return [f(0), f(8), f(4)]
}

function hueSatSwatch(params: Readonly<Record<string, number>>, hue: number): [number, number, number] {
  const p = (k: string) => params[k] ?? 0
  if (p('colorize') !== 0) {
    const l = p('lightness') / 100
    const base = 0.5
    const ll = l >= 0 ? base * (1 - l) + l : base * (1 + l)
    return hslRgb(wrapDeg(p('hue')), Math.min(1, Math.abs(params.saturation ?? 25) / 100), ll)
  }
  let dh = 0
  let ds = 0
  let dl = 0
  for (const r of HUE_RANGES) {
    const w = hueRangeWeight(rangeBounds(params, r), hue)
    dh += w * p(`${r}_hue`)
    ds += (w * p(`${r}_saturation`)) / 100
    dl += (w * p(`${r}_lightness`)) / 100
  }
  const s = Math.min(1, Math.max(0, 1 + Math.min(1, Math.max(-1, p('saturation') / 100 + ds))))
  const light = p('lightness') / 100
  let c = hslRgb(wrapDeg(hue + p('hue') + dh), s, 0.5).map((v) => (light >= 0 ? v * (1 - light) + light : v * (1 + light))) as [number, number, number]
  const m = Math.min(1, Math.abs(dl))
  if (m > 0) {
    const t = dl > 0 ? Math.max(...c) : Math.min(...c)
    c = c.map((v) => v + (t - v) * m) as [number, number, number]
  }
  return c
}

function unwrapBounds(b: readonly number[]): [number, number, number, number] {
  const u0 = b[0]!
  const u1 = u0 + wrapDeg(b[1]! - u0)
  const u2 = u1 + wrapDeg(b[2]! - b[1]!)
  const u3 = u2 + wrapDeg(b[3]! - b[2]!)
  return [u0, u1, u2, u3]
}

function HueBars({ params, range, onBounds, onCommit }: { params: Readonly<Record<string, number>>; range: HueRangeName | null; onBounds: (b: number[]) => void; onCommit: () => void }) {
  const top = useRef<HTMLCanvasElement>(null)
  const bottom = useRef<HTMLCanvasElement>(null)
  const track = useRef<HTMLDivElement>(null)
  const home = range ? unwrapBounds(HUE_RANGE_DEFAULTS[range]) : null
  const origin = home ? (home[1] + home[2]) / 2 - 180 : -180
  const raw = range ? unwrapBounds(rangeBounds(params, range)) : null
  const turn = raw ? Math.round((origin + 180 - (raw[1] + raw[2]) / 2) / 360) * 360 : 0
  const bounds = raw ? (raw.map((u) => u + turn) as [number, number, number, number]) : null
  const W = 256
  useEffect(() => {
    for (const [ref, out] of [
      [top, false],
      [bottom, true],
    ] as const) {
      const canvas = ref.current
      const ctx = canvas?.getContext('2d')
      if (!canvas || !ctx) continue
      canvas.width = W
      canvas.height = 1
      const img = ctx.createImageData(W, 1)
      for (let x = 0; x < W; x++) {
        const hue = wrapDeg(origin + (x / W) * 360)
        const c = out ? hueSatSwatch(params, hue) : hslRgb(hue, 1, 0.5)
        img.data.set([Math.round(c[0] * 255), Math.round(c[1] * 255), Math.round(c[2] * 255), 255], x * 4)
      }
      ctx.putImageData(img, 0, 0)
    }
  })
  const at = (u: number) => `${((u - origin) / 360) * 100}%`
  const drag = (handle: number) => (e: React.PointerEvent) => {
    if (!bounds) return
    e.preventDefault()
    e.stopPropagation()
    const box = track.current!.getBoundingClientRect()
    const start = [...bounds]
    const x0 = e.clientX
    dragSession(
      (ev) => {
        const d = ((ev.clientX - x0) / box.width) * 360
        const u = [...start]
        if (handle < 0) {
          for (let i = 0; i < 4; i++) u[i] = start[i]! + d
        } else {
          const lo = handle === 0 ? start[3]! - 359 : start[handle - 1]!
          const hi = handle === 3 ? start[0]! + 359 : start[handle + 1]!
          u[handle] = Math.min(hi, Math.max(lo, start[handle]! + d))
        }
        onBounds(u.map(wrapDeg))
      },
      () => onCommit(),
    )
  }
  return (
    <div className="hue-bars">
      {bounds ? (
        <span className="hue-bars-degrees">
          {wrapDeg(bounds[0])}°/{wrapDeg(bounds[1])}° {wrapDeg(bounds[2])}°\{wrapDeg(bounds[3])}°
        </span>
      ) : null}
      <canvas ref={top} className="hue-bar" />
      <div className="hue-range-track" ref={track}>
        {bounds ? (
          <>
            <span className="hue-range-fade" style={{ left: at(bounds[0]), width: `${((bounds[1] - bounds[0]) / 360) * 100}%` }} onPointerDown={drag(-1)} />
            <span className="hue-range-band" style={{ left: at(bounds[1]), width: `${((bounds[2] - bounds[1]) / 360) * 100}%` }} onPointerDown={drag(-1)} />
            <span className="hue-range-fade" style={{ left: at(bounds[2]), width: `${((bounds[3] - bounds[2]) / 360) * 100}%` }} onPointerDown={drag(-1)} />
            <span className="hue-range-handle outer" style={{ left: at(bounds[0]) }} title="Drag to change the fall-off" onPointerDown={drag(0)} />
            <span className="hue-range-handle inner" style={{ left: at(bounds[1]) }} title="Drag to change the range" onPointerDown={drag(1)} />
            <span className="hue-range-handle inner" style={{ left: at(bounds[2]) }} title="Drag to change the range" onPointerDown={drag(2)} />
            <span className="hue-range-handle outer" style={{ left: at(bounds[3]) }} title="Drag to change the fall-off" onPointerDown={drag(3)} />
          </>
        ) : null}
      </div>
      <canvas ref={bottom} className="hue-bar" />
    </div>
  )
}

function HueSaturationControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const [edit, setEdit] = useState<'master' | HueRangeName>('master')
  const fg = useApp((s) => s.fg)
  const latest = useRef(adj)
  latest.current = adj
  const colorize = (adj.params.colorize ?? 0) !== 0
  const range = colorize || edit === 'master' ? null : edit
  const prefix = range ? `${range}_` : ''
  const setParams = (params: Record<string, number>, commit: boolean) => {
    const next: Adjustment = { kind: 'hue_saturation', params }
    latest.current = next
    onChange(next)
    if (commit) onCommit?.(next)
  }
  const toggle = (on: boolean) => {
    const { colorize: _c, ...rest } = latest.current.params
    const hue = Math.round(rgbToHsv(fg)[0])
    setParams(on ? { ...rest, colorize: 1, hue, saturation: 25, lightness: 0 } : { ...rest, hue: 0, saturation: 0, lightness: 0 }, true)
  }
  const onBounds = (b: number[]) => {
    if (!range) return
    const params: Record<string, number> = { ...latest.current.params }
    RANGE_ENDS.forEach((k, i) => (params[`${range}_${k}`] = b[i]!))
    const d = HUE_RANGE_DEFAULTS[range]
    const neutral = ['hue', 'saturation', 'lightness'].every((k) => (params[`${range}_${k}`] ?? 0) === 0)
    if (neutral && RANGE_ENDS.every((k, i) => params[`${range}_${k}`] === d[i])) RANGE_ENDS.forEach((k) => delete params[`${range}_${k}`])
    setParams(params, false)
  }
  return (
    <>
      <Field label="Edit:">
        {colorize ? (
          <span className="field-static">Master</span>
        ) : (
          <Dropdown<'master' | HueRangeName> value={edit} options={HUE_EDIT} width={130} onChange={setEdit} />
        )}
      </Field>
      <SliderField {...props} key={`${prefix}hue${colorize}`} label="Hue:" name={`${prefix}hue`} min={colorize ? 0 : -180} max={colorize ? 360 : 180} />
      <SliderField {...props} key={`${prefix}sat${colorize}`} label="Saturation:" name={`${prefix}saturation`} min={colorize ? 0 : -100} max={100} fallback={colorize ? 25 : 0} />
      <SliderField {...props} key={`${prefix}light`} label="Lightness:" name={`${prefix}lightness`} min={-100} max={100} />
      <Check label="Colorize" checked={colorize} onChange={toggle} />
      <HueBars params={adj.params} range={range} onBounds={onBounds} onCommit={() => onCommit?.(latest.current)} />
    </>
  )
}

function BlackWhiteControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const p = adj.params
  const tint = (p.tint ?? 0) !== 0
  const rgb: [number, number, number] = [p.tint_r ?? TINT_DEFAULT[0], p.tint_g ?? TINT_DEFAULT[1], p.tint_b ?? TINT_DEFAULT[2]]
  const [h, s, v] = rgbToHsv(rgb)
  const set = (patch: Record<string, number>, commit: boolean) => {
    const next: Adjustment = { ...adj, params: { ...p, ...patch } }
    onChange(next)
    if (commit) onCommit?.(next)
  }
  const color = (hue: number, sat: number, commit: boolean) => {
    const c = hsvToRgb(hue, sat / 100, v > 0 ? v : TINT_DEFAULT[0] / 255)
    set({ tint_r: c[0], tint_g: c[1], tint_b: c[2] }, commit)
  }
  return (
    <>
      <SliderField {...props} label="Reds:" name="reds" min={-200} max={300} fallback={40} />
      <SliderField {...props} label="Yellows:" name="yellows" min={-200} max={300} fallback={60} />
      <SliderField {...props} label="Greens:" name="greens" min={-200} max={300} fallback={40} />
      <SliderField {...props} label="Cyans:" name="cyans" min={-200} max={300} fallback={60} />
      <SliderField {...props} label="Blues:" name="blues" min={-200} max={300} fallback={20} />
      <SliderField {...props} label="Magentas:" name="magentas" min={-200} max={300} fallback={80} />
      <Field label="">
        <Check label="Tint" checked={tint} onChange={(on) => set(on ? { tint: 1, tint_r: rgb[0], tint_g: rgb[1], tint_b: rgb[2] } : { tint: 0 }, true)} />
        <span className="color-chip" style={{ background: tint ? hex(rgb[0], rgb[1], rgb[2]) : 'transparent' }} />
      </Field>
      {tint ? (
        <>
          <Field label="Hue:">
            <Slider value={Math.round(h)} min={0} max={360} format={(x) => x.toFixed(0)} onChange={(x) => color(x, s * 100, false)} onCommit={(x) => color(x, s * 100, true)} width={props.width ?? 220} />
          </Field>
          <Field label="Saturation:">
            <Slider value={Math.round(s * 100)} min={0} max={100} format={(x) => x.toFixed(0)} onChange={(x) => color(h, x, false)} onCommit={(x) => color(h, x, true)} width={props.width ?? 220} />
          </Field>
        </>
      ) : null}
    </>
  )
}

function SliderField({
  label,
  adj,
  name,
  min,
  max,
  step = 1,
  digits = 0,
  fallback = 0,
  onChange,
  onCommit,
  width,
}: AdjustControlsProps & { label: string; name: string; min: number; max: number; step?: number; digits?: number; fallback?: number }) {
  const value = adj.params[name] ?? fallback
  const round = (v: number) => Number(v.toFixed(Math.max(digits, 0)))
  const next = (v: number): Adjustment => ({ ...adj, params: { ...adj.params, [name]: round(v) } })
  return (
    <Field label={label}>
      <Slider value={value} min={min} max={max} step={step} format={(v) => v.toFixed(digits)} onChange={(v) => onChange(next(v))} onCommit={(v) => onCommit?.(next(v))} width={width ?? 220} />
    </Field>
  )
}

const TONES = [
  { id: 'shadow', label: 'Shadows' },
  { id: 'mid', label: 'Midtones' },
  { id: 'high', label: 'Highlights' },
] as const

function ColorBalanceControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const [tone, setTone] = useState<(typeof TONES)[number]['id']>('mid')
  const preserve = (adj.params.preserve ?? 1) !== 0
  const toggle = (on: boolean) => {
    const next = { ...adj, params: { ...adj.params, preserve: on ? 1 : 0 } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <div className="tone-balance">
        <span className="muted">Tone:</span>
        {TONES.map((t) => (
          <span key={t.id} className={tone === t.id ? 'radio on' : 'radio'} onPointerUp={() => setTone(t.id)}>
            <span className="radio-dot" />
            {t.label}
          </span>
        ))}
      </div>
      <SliderField {...props} label="Cyan / Red:" name={`${tone}_r`} min={-100} max={100} />
      <SliderField {...props} label="Magenta / Green:" name={`${tone}_g`} min={-100} max={100} />
      <SliderField {...props} label="Yellow / Blue:" name={`${tone}_b`} min={-100} max={100} />
      <Check label="Preserve Luminosity" checked={preserve} onChange={toggle} />
    </>
  )
}

const PHOTO_FILTERS: ReadonlyArray<readonly [string, number, number, number]> = [
  ['Warming Filter (85)', 236, 138, 0],
  ['Warming Filter (LBA)', 250, 150, 0],
  ['Warming Filter (81)', 235, 177, 19],
  ['Cooling Filter (80)', 0, 109, 255],
  ['Cooling Filter (LBB)', 0, 181, 255],
  ['Cooling Filter (82)', 0, 181, 255],
  ['Red', 234, 26, 26],
  ['Orange', 243, 132, 23],
  ['Yellow', 249, 227, 28],
  ['Green', 25, 201, 25],
  ['Cyan', 29, 203, 234],
  ['Blue', 29, 53, 234],
  ['Violet', 155, 29, 234],
  ['Magenta', 227, 24, 227],
  ['Sepia', 172, 122, 51],
  ['Deep Red', 255, 0, 0],
  ['Deep Blue', 0, 34, 205],
  ['Deep Emerald', 0, 140, 0],
  ['Deep Yellow', 255, 213, 0],
  ['Underwater', 0, 194, 177],
]

function PhotoFilterControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const p = adj.params
  const rgb = [p.filter_r ?? 236, p.filter_g ?? 138, p.filter_b ?? 0] as const
  const current = PHOTO_FILTERS.find(([, r, g, b]) => r === rgb[0] && g === rgb[1] && b === rgb[2])?.[0] ?? 'Custom'
  const set = (patch: Record<string, number>) => {
    const next = { ...adj, params: { ...p, ...patch } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <Field label="Filter:">
        <Dropdown<string>
          value={current}
          options={[...PHOTO_FILTERS.map(([name]) => ({ id: name, label: name })), ...(current === 'Custom' ? [{ id: 'Custom', label: 'Custom' }] : [])]}
          width={190}
          onChange={(name) => {
            const f = PHOTO_FILTERS.find(([n]) => n === name)
            if (f) set({ filter_r: f[1], filter_g: f[2], filter_b: f[3] })
          }}
        />
        <span className="color-chip" style={{ background: hex(rgb[0], rgb[1], rgb[2]) }} />
      </Field>
      <SliderField {...props} label="Density:" name="density" min={1} max={100} fallback={25} />
      <Check label="Preserve Luminosity" checked={(p.preserve ?? 1) !== 0} onChange={(on) => set({ preserve: on ? 1 : 0 })} />
    </>
  )
}

const OUTPUTS = [
  { id: 'red', label: 'Red' },
  { id: 'green', label: 'Green' },
  { id: 'blue', label: 'Blue' },
] as const

function ChannelMixerControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const [output, setOutput] = useState<'red' | 'green' | 'blue'>('red')
  const mono = (adj.params.monochrome ?? 0) !== 0
  const row = mono ? 'red' : output
  const total = ['r', 'g', 'b'].reduce((sum, c) => sum + (adj.params[`${row}_${c}`] ?? (row[0] === c ? 100 : 0)), 0)
  const toggle = (on: boolean) => {
    const next = { ...adj, params: { ...adj.params, monochrome: on ? 1 : 0, ...(on ? { red_r: 40, red_g: 40, red_b: 20, red_c: 0 } : {}) } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <Field label="Output Channel:">
        {mono ? <span className="field-static">Gray</span> : <Dropdown<'red' | 'green' | 'blue'> value={output} options={OUTPUTS} width={120} onChange={setOutput} />}
      </Field>
      <Check label="Monochrome" checked={mono} onChange={toggle} />
      <SliderField {...props} key={`${row}_r`} label="Red:" name={`${row}_r`} min={-200} max={200} fallback={row === 'red' ? 100 : 0} />
      <SliderField {...props} key={`${row}_g`} label="Green:" name={`${row}_g`} min={-200} max={200} fallback={row === 'green' ? 100 : 0} />
      <SliderField {...props} key={`${row}_b`} label="Blue:" name={`${row}_b`} min={-200} max={200} fallback={row === 'blue' ? 100 : 0} />
      <span className={total === 100 ? 'muted' : 'warning-text'}>Total: {total > 0 ? '+' : ''}{total}%</span>
      <SliderField {...props} key={`${row}_c`} label="Constant:" name={`${row}_c`} min={-200} max={200} />
    </>
  )
}

const SELECTIVE_COLORS = [
  { id: 'reds', label: 'Reds' },
  { id: 'yellows', label: 'Yellows' },
  { id: 'greens', label: 'Greens' },
  { id: 'cyans', label: 'Cyans' },
  { id: 'blues', label: 'Blues' },
  { id: 'magentas', label: 'Magentas' },
  { id: 'whites', label: 'Whites' },
  { id: 'neutrals', label: 'Neutrals' },
  { id: 'blacks', label: 'Blacks' },
] as const
type SelectiveRange = (typeof SELECTIVE_COLORS)[number]['id']

function SelectiveColorControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const [range, setRange] = useState<SelectiveRange>('reds')
  const relative = (adj.params.relative ?? 1) !== 0
  const method = (on: boolean) => {
    const next = { ...adj, params: { ...adj.params, relative: on ? 1 : 0 } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <Field label="Colors:">
        <Dropdown<SelectiveRange> value={range} options={SELECTIVE_COLORS} width={130} onChange={setRange} />
      </Field>
      <SliderField {...props} key={`${range}_c`} label="Cyan:" name={`${range}_c`} min={-100} max={100} />
      <SliderField {...props} key={`${range}_m`} label="Magenta:" name={`${range}_m`} min={-100} max={100} />
      <SliderField {...props} key={`${range}_y`} label="Yellow:" name={`${range}_y`} min={-100} max={100} />
      <SliderField {...props} key={`${range}_k`} label="Black:" name={`${range}_k`} min={-100} max={100} />
      <span className="muted">Method</span>
      <Check label="Relative" checked={relative} onChange={() => method(true)} />
      <Check label="Absolute" checked={!relative} onChange={() => method(false)} />
    </>
  )
}

const hex = (r: number, g: number, b: number) => `rgb(${r}, ${g}, ${b})`

const OPAQUE_STOPS = [
  { at: 0, mid: 0.5, opacity: 1 },
  { at: 1, mid: 0.5, opacity: 1 },
]

function GradientMapControls({ adj, onChange, onCommit }: AdjustControlsProps) {
  const [reversed, setReversed] = useState(false)
  const [editing, setEditing] = useState(false)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const p = adj.params
  const stops: readonly WireColorStop[] = adj.stops ?? [
    { at: 0, mid: 0.5, color: [p.from_r ?? 0, p.from_g ?? 0, p.from_b ?? 0] },
    { at: 1, mid: 0.5, color: [p.to_r ?? 255, p.to_g ?? 255, p.to_b ?? 255] },
  ]
  const apply = (next: readonly WireColorStop[]) => {
    const first = next[0]!.color
    const last = next[next.length - 1]!.color
    const plain = next.length === 2 && next[0]!.at === 0 && next[1]!.at === 1 && next[0]!.mid === 0.5
    const params = { ...p, from_r: first[0], from_g: first[1], from_b: first[2], to_r: last[0], to_g: last[1], to_b: last[2] }
    const out: Adjustment = plain ? { kind: adj.kind, params } : { kind: adj.kind, params, stops: next }
    onChange(out)
    onCommit?.(out)
  }
  return (
    <>
      <span className="muted">Gradient Used for Grayscale Mapping</span>
      <span className="gradient-map-bar" title="Click to edit the gradient" onPointerUp={() => setEditing(true)}>
        <ImageCanvas width={300} height={22} data={gradientSwatch(300, 22, { colors: stops, opacities: [] }, null)} />
      </span>
      <Check label="Dither" checked={false} disabled />
      <Check
        label="Reverse"
        checked={reversed}
        onChange={() => {
          setReversed(!reversed)
          apply(flip(stops))
        }}
      />
      {editing ? (
        <GradientEditor
          initial={{ name: 'Custom', colors: stops, opacities: OPAQUE_STOPS }}
          opacity={false}
          onCancel={() => setEditing(false)}
          onOk={(def) => {
            setEditing(false)
            apply(resolveGradient(def, false, fg, bg).colors)
          }}
        />
      ) : null}
    </>
  )
}

export function AdjustControls(props: AdjustControlsProps) {
  const { adj, bins } = props
  switch (adj.kind) {
    case 'levels':
      return <LevelsControls {...props} />
    case 'curves':
      return <CurvesControls {...props} />
    case 'hue_saturation':
      return <HueSaturationControls {...props} />
    case 'brightness_contrast':
      return (
        <>
          <SliderField {...props} label="Brightness:" name="brightness" min={-150} max={150} />
          <SliderField {...props} label="Contrast:" name="contrast" min={-50} max={100} />
        </>
      )
    case 'threshold':
      return (
        <>
          <Histogram bins={bins?.l ?? null} marks={[adj.params.level ?? 128]} />
          <SliderField {...props} label="Threshold Level:" name="level" min={1} max={255} width={200} />
        </>
      )
    case 'posterize':
      return <SliderField {...props} label="Levels:" name="levels" min={2} max={255} width={200} />
    case 'exposure':
      return (
        <>
          <SliderField {...props} label="Exposure:" name="exposure" min={-20} max={20} step={0.01} digits={2} />
          <SliderField {...props} label="Offset:" name="offset" min={-0.5} max={0.5} step={0.0001} digits={4} />
          <SliderField {...props} label="Gamma Correction:" name="gamma" min={0.01} max={9.99} step={0.01} digits={2} fallback={1} />
        </>
      )
    case 'vibrance':
      return (
        <>
          <SliderField {...props} label="Vibrance:" name="vibrance" min={-100} max={100} />
          <SliderField {...props} label="Saturation:" name="saturation" min={-100} max={100} />
        </>
      )
    case 'color_balance':
      return <ColorBalanceControls {...props} />
    case 'black_white':
      return <BlackWhiteControls {...props} />
    case 'gradient_map':
      return <GradientMapControls {...props} />
    case 'photo_filter':
      return <PhotoFilterControls {...props} />
    case 'channel_mixer':
      return <ChannelMixerControls {...props} />
    case 'selective_color':
      return <SelectiveColorControls {...props} />
    default:
      return <span className="muted">This adjustment has no settings.</span>
  }
}

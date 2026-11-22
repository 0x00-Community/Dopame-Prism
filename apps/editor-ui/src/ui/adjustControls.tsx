import { useEffect, useRef, useState } from 'react'
import type { Adjustment } from '../core/types.ts'
import { Field, Slider } from './widgets.tsx'

// The controls of each adjustment kind, shared by the Image > Adjustments dialogs
// (destructive) and the Properties panel of an adjustment layer. `onChange` fires on
// every edit (preview); `onCommit` when a gesture ends (slider or curve released,
// field left or Enter), which is when the Properties panel records a history step.

export interface AdjustControlsProps {
  readonly adj: Adjustment
  readonly onChange: (adj: Adjustment) => void
  readonly onCommit?: (adj: Adjustment) => void
  readonly bins: Uint32Array | null
  readonly width?: number
}

export function Histogram({ bins, marks }: { bins: Uint32Array | null; marks?: readonly number[] }) {
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx) return
    canvas.width = 256
    canvas.height = 100
    ctx.clearRect(0, 0, 256, 100)
    if (bins) {
      const sorted = [...bins].sort((a, b) => a - b)
      const top = Math.max(1, sorted[Math.floor(sorted.length * 0.995)] ?? 1)
      ctx.fillStyle = '#c8c8c8'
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

export function NumberBox({ value, onChange, onCommit, width }: { value: string; onChange: (v: string) => void; onCommit?: () => void; width?: number }) {
  return (
    <input
      value={value}
      style={width ? { width } : undefined}
      onChange={(e) => onChange(e.target.value)}
      onBlur={() => onCommit?.()}
      onKeyDown={(e) => {
        if (e.key === 'Enter') onCommit?.()
        else e.stopPropagation()
      }}
    />
  )
}

function clampInt(text: string, min: number, max: number, fallback: number): number {
  const v = parseInt(text, 10)
  return Number.isFinite(v) ? Math.min(max, Math.max(min, v)) : fallback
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

function CurveGraph({
  points,
  onChange,
  onCommit,
  bins,
}: {
  points: ReadonlyArray<readonly [number, number]>
  onChange: (p: Array<[number, number]>) => void
  onCommit?: (p: Array<[number, number]>) => void
  bins: Uint32Array | null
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
      const sorted = [...bins].sort((a, b) => a - b)
      const top = Math.max(1, sorted[Math.floor(sorted.length * 0.995)] ?? 1)
      ctx.fillStyle = '#3c3c3c'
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
    ctx.strokeStyle = '#e8e8e8'
    ctx.beginPath()
    lut.forEach((v, x) => (x === 0 ? ctx.moveTo(x + 0.5, 255.5 - v) : ctx.lineTo(x + 0.5, 255.5 - v)))
    ctx.stroke()
    for (const [x, y] of points) {
      ctx.fillStyle = '#e8e8e8'
      ctx.fillRect(x - 3, 255 - y - 3, 7, 7)
    }
  })
  const toCurve = (e: { clientX: number; clientY: number }): [number, number] => {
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
        let list = points.map((p) => [p[0], p[1]] as [number, number])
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
        const up = () => {
          window.removeEventListener('pointermove', move)
          window.removeEventListener('pointerup', up)
          onCommit?.(list)
        }
        window.addEventListener('pointermove', move)
        window.addEventListener('pointerup', up)
      }}
    />
  )
}

function LevelsControls({ adj, onChange, onCommit, bins }: AdjustControlsProps) {
  const p = adj.params
  const [text, setText] = useState(() => ({
    ib: String(p.in_black ?? 0),
    gamma: (p.gamma ?? 1).toFixed(2),
    iw: String(p.in_white ?? 255),
    ob: String(p.out_black ?? 0),
    ow: String(p.out_white ?? 255),
  }))
  const parse = (t: typeof text): Adjustment => {
    const inBlack = clampInt(t.ib, 0, 253, 0)
    const g = parseFloat(t.gamma)
    return {
      kind: 'levels',
      params: {
        in_black: inBlack,
        in_white: Math.max(inBlack + 2, clampInt(t.iw, 2, 255, 255)),
        gamma: Number.isFinite(g) ? Math.min(9.99, Math.max(0.1, g)) : 1,
        out_black: clampInt(t.ob, 0, 255, 0),
        out_white: clampInt(t.ow, 0, 255, 255),
      },
    }
  }
  const set = (key: keyof typeof text) => (v: string) => {
    const next = { ...text, [key]: v }
    setText(next)
    onChange(parse(next))
  }
  const commit = () => onCommit?.(parse(text))
  const cur = parse(text).params
  const mid = cur.in_black! + (cur.in_white! - cur.in_black!) * Math.pow(0.5, cur.gamma!)
  return (
    <>
      <span className="muted">Input Levels:</span>
      <Histogram bins={bins} marks={[cur.in_black!, mid, cur.in_white!]} />
      <div className="levels-row">
        <NumberBox value={text.ib} onChange={set('ib')} onCommit={commit} />
        <NumberBox value={text.gamma} onChange={set('gamma')} onCommit={commit} />
        <NumberBox value={text.iw} onChange={set('iw')} onCommit={commit} />
      </div>
      <span className="muted">Output Levels:</span>
      <div className="levels-row">
        <NumberBox value={text.ob} onChange={set('ob')} onCommit={commit} />
        <NumberBox value={text.ow} onChange={set('ow')} onCommit={commit} />
      </div>
    </>
  )
}

function SliderField({ label, adj, name, min, max, onChange, onCommit, width }: AdjustControlsProps & { label: string; name: string; min: number; max: number }) {
  const value = adj.params[name] ?? 0
  const next = (v: number): Adjustment => ({ ...adj, params: { ...adj.params, [name]: v } })
  return (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}`} onChange={(v) => onChange(next(v))} onCommit={(v) => onCommit?.(next(v))} width={width ?? 220} />
    </Field>
  )
}

export function AdjustControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit, bins } = props
  switch (adj.kind) {
    case 'levels':
      return <LevelsControls {...props} />
    case 'curves': {
      const points = adj.points ?? [
        [0, 0],
        [255, 255],
      ]
      const next = (p: Array<[number, number]>): Adjustment => ({ kind: 'curves', params: {}, lut: curveLut(p), points: p })
      return (
        <>
          <CurveGraph points={points} onChange={(p) => onChange(next(p))} onCommit={(p) => onCommit?.(next(p))} bins={bins} />
          <span className="muted">Click to add a point, drag to move it, drag it off the graph to delete it.</span>
        </>
      )
    }
    case 'hue_saturation':
      return (
        <>
          <SliderField {...props} label="Hue:" name="hue" min={-180} max={180} />
          <SliderField {...props} label="Saturation:" name="saturation" min={-100} max={100} />
          <SliderField {...props} label="Lightness:" name="lightness" min={-100} max={100} />
        </>
      )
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
          <Histogram bins={bins} marks={[adj.params.level ?? 128]} />
          <SliderField {...props} label="Threshold Level:" name="level" min={1} max={255} width={200} />
        </>
      )
    case 'posterize':
      return <SliderField {...props} label="Levels:" name="levels" min={2} max={255} width={200} />
    default:
      return <span className="muted">This adjustment has no settings.</span>
  }
}

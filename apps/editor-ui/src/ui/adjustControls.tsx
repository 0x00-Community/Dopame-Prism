import { useEffect, useRef, useState } from 'react'
import { flip, gradientSwatch, resolveGradient } from '../core/gradient.ts'
import { useApp } from '../core/store.ts'
import type { Adjustment, WireColorStop } from '../core/types.ts'
import { GradientEditor } from './dialogs/gradientEditor.tsx'
import { Check, Dropdown, Field, ImageCanvas, Slider } from './widgets.tsx'
import { dragSession } from './drag.ts'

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
        dragSession(move, () => onCommit?.(list))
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
  const latest = useRef(text)
  latest.current = text
  const commit = () => onCommit?.(parse(latest.current))
  const cur = parse(text).params
  const mid = cur.in_black! + (cur.in_white! - cur.in_black!) * Math.pow(0.5, cur.gamma!)
  const dragInput = (i: number, v: number) => {
    const t = latest.current
    const ib = Number(t.ib)
    const iw = Number(t.iw)
    let next = t
    if (i === 0) next = { ...t, ib: String(Math.min(v, iw - 2)) }
    else if (i === 2) next = { ...t, iw: String(Math.max(v, ib + 2)) }
    else {
      const ratio = Math.min(0.99, Math.max(0.01, (v - ib) / Math.max(1, iw - ib)))
      next = { ...t, gamma: Math.min(9.99, Math.max(0.1, Math.log(ratio) / Math.log(0.5))).toFixed(2) }
    }
    latest.current = next
    setText(next)
    onChange(parse(next))
  }
  const dragOutput = (i: number, v: number) => {
    const next = i === 0 ? { ...latest.current, ob: String(v) } : { ...latest.current, ow: String(v) }
    latest.current = next
    setText(next)
    onChange(parse(next))
  }
  return (
    <>
      <span className="muted">Input Levels:</span>
      <Histogram bins={bins} marks={[cur.in_black!, mid, cur.in_white!]} />
      <TriangleSlider values={[cur.in_black!, mid, cur.in_white!]} onDrag={dragInput} onEnd={commit} />
      <div className="levels-row">
        <NumberBox value={text.ib} onChange={set('ib')} onCommit={commit} />
        <NumberBox value={text.gamma} onChange={set('gamma')} onCommit={commit} />
        <NumberBox value={text.iw} onChange={set('iw')} onCommit={commit} />
      </div>
      <span className="muted">Output Levels:</span>
      <TriangleSlider values={[cur.out_black!, cur.out_white!]} onDrag={dragOutput} onEnd={commit} gradient />
      <div className="levels-row">
        <NumberBox value={text.ob} onChange={set('ob')} onCommit={commit} />
        <NumberBox value={text.ow} onChange={set('ow')} onCommit={commit} />
      </div>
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
          <span className="muted curves-hint">Click to add a point, drag to move it, drag it off the graph to delete it.</span>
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
      return (
        <>
          <SliderField {...props} label="Reds:" name="reds" min={-200} max={300} fallback={40} />
          <SliderField {...props} label="Yellows:" name="yellows" min={-200} max={300} fallback={60} />
          <SliderField {...props} label="Greens:" name="greens" min={-200} max={300} fallback={40} />
          <SliderField {...props} label="Cyans:" name="cyans" min={-200} max={300} fallback={60} />
          <SliderField {...props} label="Blues:" name="blues" min={-200} max={300} fallback={20} />
          <SliderField {...props} label="Magentas:" name="magentas" min={-200} max={300} fallback={80} />
          <Check label="Tint" checked={false} disabled />
        </>
      )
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

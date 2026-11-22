import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { discardJournals, recoverJournals } from '../core/recovery.ts'
import { store, useDoc } from '../core/store.ts'
import { Check } from './chrome.tsx'
import type { Adjustment, FilterPreview } from '../core/types.ts'
import { Dropdown, Field, Icon, Slider } from './widgets.tsx'

type Resample = 'bicubic' | 'bilinear' | 'nearest'

const RESAMPLE: ReadonlyArray<{ id: Resample; label: string }> = [
  { id: 'bicubic', label: 'Bicubic (smooth gradients)' },
  { id: 'bilinear', label: 'Bilinear' },
  { id: 'nearest', label: 'Nearest Neighbor (hard edges)' },
]

function megabytes(w: number, h: number): string {
  return `${((w * h * 3) / 2 ** 20).toFixed(1)}M`
}

function digits(value: string): number {
  return Number(value.replace(/[^\d]/g, '')) || 0
}

function useEnter(run: () => void): void {
  const latest = useRef(run)
  latest.current = run
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Enter') return
      e.preventDefault()
      latest.current()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
}

function close(): void {
  store.set({ dialog: null })
}

function useHistogram(): Uint32Array | null {
  const [bins, setBins] = useState<Uint32Array | null>(null)
  useEffect(() => {
    void actions.layerHistogram().then(setBins)
  }, [])
  return bins
}

function Histogram({ bins, marks }: { bins: Uint32Array | null; marks?: readonly number[] }) {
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

function useAdjustPreview(adj: Adjustment, preview: boolean): void {
  useEffect(() => {
    actions.previewAdjust(preview ? adj : null)
  }, [JSON.stringify(adj), preview])
  useEffect(() => () => actions.previewAdjust(null), [])
}

function NumberBox({ value, onChange, width }: { value: string; onChange: (v: string) => void; width?: number }) {
  return <input value={value} style={width ? { width } : undefined} onChange={(e) => onChange(e.target.value)} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
}

function clampInt(text: string, min: number, max: number, fallback: number): number {
  const v = parseInt(text, 10)
  return Number.isFinite(v) ? Math.min(max, Math.max(min, v)) : fallback
}

export function LevelsDialog() {
  const bins = useHistogram()
  const [ib, setIb] = useState('0')
  const [gamma, setGamma] = useState('1.00')
  const [iw, setIw] = useState('255')
  const [ob, setOb] = useState('0')
  const [ow, setOw] = useState('255')
  const [preview, setPreview] = useState(true)
  const inBlack = clampInt(ib, 0, 253, 0)
  const inWhite = Math.max(inBlack + 2, clampInt(iw, 2, 255, 255))
  const g = parseFloat(gamma)
  const params = { in_black: inBlack, in_white: inWhite, gamma: Number.isFinite(g) ? Math.min(9.99, Math.max(0.1, g)) : 1, out_black: clampInt(ob, 0, 255, 0), out_white: clampInt(ow, 0, 255, 255) }
  const adj: Adjustment = { kind: 'levels', params }
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  const mid = inBlack + (inWhite - inBlack) * Math.pow(0.5, params.gamma)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Levels</div>
        <div className="dialog-body column">
          <Field label="Preset:">
            <span className="field-static">Default</span>
          </Field>
          <Field label="Channel:">
            <span className="field-static">RGB</span>
          </Field>
          <span className="muted">Input Levels:</span>
          <Histogram bins={bins} marks={[inBlack, mid, inWhite]} />
          <div className="levels-row">
            <NumberBox value={ib} onChange={setIb} />
            <NumberBox value={gamma} onChange={setGamma} />
            <NumberBox value={iw} onChange={setIw} />
          </div>
          <span className="muted">Output Levels:</span>
          <div className="levels-row">
            <NumberBox value={ob} onChange={setOb} />
            <NumberBox value={ow} onChange={setOw} />
          </div>
          <Check label="Preview" checked={preview} onChange={setPreview} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function HueSaturationDialog() {
  const [hue, setHue] = useState(0)
  const [saturation, setSaturation] = useState(0)
  const [lightness, setLightness] = useState(0)
  const [preview, setPreview] = useState(true)
  const adj: Adjustment = { kind: 'hue_saturation', params: { hue, saturation, lightness } }
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Hue/Saturation</div>
        <div className="dialog-body column adjust">
          <Field label="Preset:">
            <span className="field-static">Default</span>
          </Field>
          <Field label="Range:">
            <span className="field-static">Master</span>
          </Field>
          <Field label="Hue:">
            <Slider value={hue} min={-180} max={180} format={(v) => `${v}`} onChange={setHue} width={220} />
          </Field>
          <Field label="Saturation:">
            <Slider value={saturation} min={-100} max={100} format={(v) => `${v}`} onChange={setSaturation} width={220} />
          </Field>
          <Field label="Lightness:">
            <Slider value={lightness} min={-100} max={100} format={(v) => `${v}`} onChange={setLightness} width={220} />
          </Field>
          <div className="dialog-form">
            <Check label="Colorize" checked={false} disabled />
            <Check label="Preview" checked={preview} onChange={setPreview} />
          </div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function ThresholdDialog() {
  const bins = useHistogram()
  const [level, setLevel] = useState(128)
  const [preview, setPreview] = useState(true)
  const adj: Adjustment = { kind: 'threshold', params: { level } }
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Threshold</div>
        <div className="dialog-body column adjust">
          <Histogram bins={bins} marks={[level]} />
          <Field label="Threshold Level:">
            <Slider value={level} min={1} max={255} format={(v) => `${v}`} onChange={setLevel} width={200} />
          </Field>
          <Check label="Preview" checked={preview} onChange={setPreview} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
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

function CurveGraph({ points, onChange, bins }: { points: ReadonlyArray<readonly [number, number]>; onChange: (p: Array<[number, number]>) => void; bins: Uint32Array | null }) {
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
        if (index < 0) {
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
        }
        window.addEventListener('pointermove', move)
        window.addEventListener('pointerup', up)
      }}
    />
  )
}

export function CurvesDialog() {
  const bins = useHistogram()
  const [points, setPoints] = useState<Array<[number, number]>>([
    [0, 0],
    [255, 255],
  ])
  const [preview, setPreview] = useState(true)
  const adj: Adjustment = { kind: 'curves', params: {}, lut: curveLut(points) }
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Curves</div>
        <div className="dialog-body column">
          <Field label="Preset:">
            <span className="field-static">Default</span>
          </Field>
          <Field label="Channel:">
            <span className="field-static">RGB</span>
          </Field>
          <CurveGraph points={points} onChange={setPoints} bins={bins} />
          <span className="muted">Click to add a point, drag to move it, drag it off the graph to delete it.</span>
          <Check label="Preview" checked={preview} onChange={setPreview} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function BrightnessContrastDialog() {
  const [brightness, setBrightness] = useState(0)
  const [contrast, setContrast] = useState(0)
  const [preview, setPreview] = useState(true)
  const adj: Adjustment = { kind: 'brightness_contrast', params: { brightness, contrast } }
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Brightness/Contrast</div>
        <div className="dialog-body column adjust">
          <Field label="Brightness:">
            <Slider value={brightness} min={-150} max={150} format={(v) => `${v}`} onChange={setBrightness} width={220} />
          </Field>
          <Field label="Contrast:">
            <Slider value={contrast} min={-50} max={100} format={(v) => `${v}`} onChange={setContrast} width={220} />
          </Field>
          <div className="dialog-form">
            <Check label="Use Legacy" checked={false} disabled />
            <Check label="Preview" checked={preview} onChange={setPreview} />
          </div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function PosterizeDialog() {
  const [levels, setLevels] = useState(4)
  const [preview, setPreview] = useState(true)
  const adj: Adjustment = { kind: 'posterize', params: { levels } }
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">Posterize</div>
        <div className="dialog-body column adjust">
          <Field label="Levels:">
            <Slider value={levels} min={2} max={255} format={(v) => `${v}`} onChange={setLevels} width={200} />
          </Field>
          <Check label="Preview" checked={preview} onChange={setPreview} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function FeatherDialog() {
  const [radius, setRadius] = useState(5)
  const valid = radius > 0 && radius <= 250
  const ok = () => {
    if (!valid) return
    close()
    actions.featherSelection(radius)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">Feather Selection</div>
        <div className="dialog-body column">
          <div className="dialog-form">
            <Field label="Feather Radius:">
              <input value={String(radius)} onChange={(e) => setRadius(digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
            </Field>
            <span className="muted">pixels</span>
          </div>
          <Check label="Apply effect at canvas bounds" checked={false} disabled />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function ImageSizeDialog() {
  const doc = useDoc()
  const W = doc?.snapshot.width ?? 1
  const H = doc?.snapshot.height ?? 1
  const [w, setW] = useState(W)
  const [h, setH] = useState(H)
  const [linked, setLinked] = useState(true)
  const [resample, setResample] = useState<Resample>('bicubic')
  const valid = w >= 1 && h >= 1 && w <= 16384 && h <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (w !== W || h !== H) actions.resizeImage(w, h, resample)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Image Size</div>
        <div className="dialog-body column">
          <div className="muted">
            Image Size: {megabytes(w, h)} (was {megabytes(W, H)}) · Dimensions: {W} px × {H} px
          </div>
          <div className="size-grid">
            <span className={linked ? 'size-link on' : 'size-link'} title="Constrain proportions" onPointerUp={() => setLinked(!linked)}>
              <Icon name="link" size={14} />
            </span>
            <div className="dialog-form">
              <Field label="Width">
                <input
                  value={String(w)}
                  onChange={(e) => {
                    const v = digits(e.target.value)
                    setW(v)
                    if (linked) setH(Math.max(1, Math.round((v * H) / W)))
                  }}
                  onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()}
                />
              </Field>
              <Field label="Height">
                <input
                  value={String(h)}
                  onChange={(e) => {
                    const v = digits(e.target.value)
                    setH(v)
                    if (linked) setW(Math.max(1, Math.round((v * W) / H)))
                  }}
                  onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()}
                />
              </Field>
              <Field label="Resample">
                <Dropdown<Resample> value={resample} options={RESAMPLE} onChange={setResample} width={210} />
              </Field>
            </div>
          </div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

const ANCHORS: ReadonlyArray<readonly [number, number]> = [
  [0, 0],
  [0.5, 0],
  [1, 0],
  [0, 0.5],
  [0.5, 0.5],
  [1, 0.5],
  [0, 1],
  [0.5, 1],
  [1, 1],
]

export function CanvasSizeDialog() {
  const doc = useDoc()
  const W = doc?.snapshot.width ?? 1
  const H = doc?.snapshot.height ?? 1
  const [w, setW] = useState(W)
  const [h, setH] = useState(H)
  const [relative, setRelative] = useState(false)
  const [anchor, setAnchor] = useState<readonly [number, number]>([0.5, 0.5])
  const width = relative ? W + w : w
  const height = relative ? H + h : h
  const valid = width >= 1 && height >= 1 && width <= 16384 && height <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (width !== W || height !== H) actions.resizeCanvas(width, height, anchor)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Canvas Size</div>
        <div className="dialog-body column">
          <div className="muted">
            Current Size: {megabytes(W, H)} · Width: {W} px · Height: {H} px
          </div>
          <div className="muted">New Size: {megabytes(Math.max(width, 0), Math.max(height, 0))}</div>
          <div className="size-grid">
            <div className="dialog-form">
              <Field label="Width">
                <input value={String(w)} onChange={(e) => setW((e.target.value.trim().startsWith('-') ? -1 : 1) * digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
              </Field>
              <Field label="Height">
                <input value={String(h)} onChange={(e) => setH((e.target.value.trim().startsWith('-') ? -1 : 1) * digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
              </Field>
              <Check
                label="Relative"
                checked={relative}
                onChange={(v) => {
                  setRelative(v)
                  setW(v ? 0 : W)
                  setH(v ? 0 : H)
                }}
              />
            </div>
            <div className="anchor-block">
              <span className="muted">Anchor:</span>
              <div className="anchor-grid">
                {ANCHORS.map((a) => (
                  <span key={a.join(',')} className={a[0] === anchor[0] && a[1] === anchor[1] ? 'anchor on' : 'anchor'} onPointerUp={() => setAnchor(a)} />
                ))}
              </div>
            </div>
          </div>
          <div className="muted">Canvas extension color: Background (on the Background layer; other layers get transparency)</div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

const RADIUS_MIN = 0.1
const RADIUS_MAX = 250
const RADIUS_TICKS = 1000

function radiusOf(tick: number): number {
  return Math.round(RADIUS_MIN * (RADIUS_MAX / RADIUS_MIN) ** (tick / RADIUS_TICKS) * 10) / 10
}

function tickOf(radius: number): number {
  return Math.round((RADIUS_TICKS * Math.log(radius / RADIUS_MIN)) / Math.log(RADIUS_MAX / RADIUS_MIN))
}

function clampFloat(text: string, min: number, max: number, fallback: number): number {
  const v = parseFloat(text)
  return Number.isFinite(v) ? Math.min(max, Math.max(min, v)) : fallback
}

function useFilterPreview(filter: FilterPreview, preview: boolean): () => void {
  const applied = useRef(false)
  useEffect(() => {
    actions.previewFilter(preview ? filter : null)
  }, [JSON.stringify(filter), preview])
  useEffect(
    () => () => {
      if (!applied.current) actions.previewFilter(null)
    },
    [],
  )
  return () => {
    applied.current = true
    actions.applyFilter(filter)
    close()
  }
}

function RadiusField({ text, onText, fallback }: { text: string; onText: (v: string) => void; fallback: number }) {
  const radius = clampFloat(text, RADIUS_MIN, RADIUS_MAX, fallback)
  return (
    <>
      <Field label="Radius:">
        <NumberBox value={text} onChange={onText} width={64} />
        <span className="field-unit">Pixels</span>
      </Field>
      <Slider value={tickOf(radius)} min={0} max={RADIUS_TICKS} onChange={(t) => onText(String(radiusOf(t)))} width={260} />
    </>
  )
}

export function GaussianBlurDialog() {
  const [text, setText] = useState('1.0')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'gaussian_blur', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 1) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Gaussian Blur</div>
        <div className="dialog-body column adjust">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <RadiusField text={text} onText={setText} fallback={1} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function UnsharpMaskDialog() {
  const [amount, setAmount] = useState(100)
  const [text, setText] = useState('1.0')
  const [threshold, setThreshold] = useState(0)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'unsharp_mask', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 1), amount: amount / 100, threshold }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Unsharp Mask</div>
        <div className="dialog-body column adjust">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <Field label="Amount:">
            <Slider value={amount} min={1} max={500} format={(v) => `${v}%`} onChange={setAmount} width={220} />
          </Field>
          <RadiusField text={text} onText={setText} fallback={1} />
          <Field label="Threshold:">
            <Slider value={threshold} min={0} max={255} format={(v) => `${v} levels`} onChange={setThreshold} width={220} />
          </Field>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

function CompatSection({ title, items }: { title: string; items: readonly string[] }) {
  if (items.length === 0) return null
  return (
    <div className="compat-section">
      <span className="muted">{title}</span>
      <ul className="compat-list">
        {items.map((item, i) => (
          <li key={i}>{item}</li>
        ))}
      </ul>
    </div>
  )
}

export function CompatDialog() {
  const compat = store.state.compat
  const ok = () => store.set({ dialog: null, compat: null })
  useEnter(ok)
  if (!compat) return null
  const { report } = compat
  const lead =
    compat.action === 'open'
      ? `“${compat.file}” uses features this editor does not support yet. It was opened with these changes:`
      : `Some parts of the document cannot be stored in “${compat.file}”:`
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">PSD Compatibility</div>
        <div className="dialog-body column">
          <span>{lead}</span>
          <CompatSection title="Changed" items={report.degraded} />
          <CompatSection title="Not kept" items={report.lost} />
          <CompatSection title="Kept" items={report.preserved} />
        </div>
        <div className="dialog-actions">
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function RecoverDialog() {
  const journals = store.state.journals
  const close = () => store.set({ dialog: null, journals: [] })
  const recover = () => {
    close()
    void recoverJournals(journals)
  }
  const discard = () => {
    close()
    void discardJournals(journals)
  }
  useEnter(recover)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Recover Documents</div>
        <div className="dialog-body column">
          <span>These documents were open when the editor last stopped. Recover them to their last saved step?</span>
          <ul className="compat-list">
            {journals.map((j) => (
              <li key={j.journal_id}>
                {j.name} · {j.width} × {j.height} · step {j.revision} · {new Date(j.time_ms).toLocaleString()}
                {j.recoverable ? '' : ' · cannot be recovered (written by an older version)'}
              </li>
            ))}
          </ul>
          <span className="muted">Undo history is not recovered.</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={discard}>Discard</button>
          <button className="primary" onPointerUp={recover}>
            Recover
          </button>
        </div>
      </div>
    </div>
  )
}

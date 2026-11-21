import { useEffect, useRef, useState } from 'react'
import * as actions from '../core/actions.ts'
import { store, useDoc } from '../core/store.ts'
import { Check } from './chrome.tsx'
import type { Adjustment } from '../gpu/engine.ts'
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

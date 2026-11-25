import { useEffect, useMemo, useRef, useState } from 'react'
import { cmykToRgb, hsvToRgb, labInGamut, labToRgb, parseHex, rgbToCmyk, rgbToHex, rgbToHsv, rgbToLab, webSafe } from '../../model/color.ts'
import { store, useApp } from '../../state/store.ts'
import type { Rgb } from '../../model/types.ts'
import { dragWithin } from '../widgets/drag.ts'
import { Check, ImageCanvas, NumberField } from '../widgets/widgets.tsx'

const SIZE = 256
const STRIP = 20

type Mode = 'H' | 'S' | 'Bv' | 'R' | 'G' | 'B' | 'L' | 'a' | 'b'

interface Color {
  readonly rgb: Rgb
  readonly hsb: readonly [number, number, number]
  readonly lab: readonly [number, number, number]
}

function fromRgb(rgb: Rgb, hue?: number): Color {
  const [h, s, v] = rgbToHsv(rgb)
  return {
    rgb,
    hsb: [s === 0 || v === 0 ? (hue ?? h) : h, s, v],
    lab: rgbToLab(rgb),
  }
}

function fromHsb(h: number, s: number, v: number): Color {
  const rgb = hsvToRgb(h, s, v)
  return { rgb, hsb: [h, s, v], lab: rgbToLab(rgb) }
}

function fromLab(l: number, a: number, b: number, hue: number): Color {
  const rgb = labToRgb(l, a, b)
  return { ...fromRgb(rgb, hue), lab: [l, a, b] }
}

const RANGES: Record<Mode, readonly [number, number]> = {
  H: [0, 360],
  S: [0, 1],
  Bv: [0, 1],
  R: [0, 255],
  G: [0, 255],
  B: [0, 255],
  L: [0, 100],
  a: [-128, 127],
  b: [-128, 127],
}

function valueOf(c: Color, m: Mode): number {
  switch (m) {
    case 'H':
      return c.hsb[0]
    case 'S':
      return c.hsb[1]
    case 'Bv':
      return c.hsb[2]
    case 'R':
      return c.rgb[0]
    case 'G':
      return c.rgb[1]
    case 'B':
      return c.rgb[2]
    case 'L':
      return c.lab[0]
    case 'a':
      return c.lab[1]
    case 'b':
      return c.lab[2]
  }
}

const AXES: Record<Mode, readonly [Mode, Mode]> = {
  H: ['S', 'Bv'],
  S: ['H', 'Bv'],
  Bv: ['H', 'S'],
  R: ['B', 'G'],
  G: ['B', 'R'],
  B: ['R', 'G'],
  L: ['a', 'b'],
  a: ['b', 'L'],
  b: ['a', 'L'],
}

function withValues(c: Color, set: Partial<Record<Mode, number>>): Color {
  const keys = Object.keys(set) as Mode[]
  if (keys.some((k) => k === 'H' || k === 'S' || k === 'Bv')) return fromHsb(set.H ?? c.hsb[0], set.S ?? c.hsb[1], set.Bv ?? c.hsb[2])
  if (keys.some((k) => k === 'R' || k === 'G' || k === 'B')) {
    const r = Math.round(set.R ?? c.rgb[0])
    const g = Math.round(set.G ?? c.rgb[1])
    const b = Math.round(set.B ?? c.rgb[2])
    return fromRgb([r, g, b], c.hsb[0])
  }
  return fromLab(set.L ?? c.lab[0], set.a ?? c.lab[1], set.b ?? c.lab[2], c.hsb[0])
}

function lerp(m: Mode, f: number): number {
  const [lo, hi] = RANGES[m]
  return lo + (hi - lo) * f
}

function fraction(m: Mode, v: number): number {
  const [lo, hi] = RANGES[m]
  return (v - lo) / (hi - lo)
}

function paint(w: number, h: number, at: (fx: number, fy: number) => Rgb): Uint8ClampedArray {
  const out = new Uint8ClampedArray(w * h * 4)
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const [r, g, b] = at(x / (w - 1), y / (h - 1))
      const i = (y * w + x) * 4
      out[i] = r
      out[i + 1] = g
      out[i + 2] = b
      out[i + 3] = 255
    }
  }
  return out
}

function fieldColor(c: Color, mode: Mode, fx: number, fy: number): Color {
  const [ax, ay] = AXES[mode]
  return withValues(c, { [ax]: lerp(ax, fx), [ay]: lerp(ay, 1 - fy) })
}

function stripColor(c: Color, mode: Mode, fy: number): Color {
  if (mode === 'H') return fromHsb(lerp('H', 1 - fy), 1, 1)
  return withValues(c, { [mode]: lerp(mode, 1 - fy) })
}

function Radio({ mode, current, onPick, label }: { mode: Mode; current: Mode; onPick: (m: Mode) => void; label: string }) {
  return (
    <label className="picker-radio">
      <input type="radio" name="picker-mode" checked={mode === current} onChange={() => onPick(mode)} aria-label={`Show ${label}`} />
      <span>{label}</span>
    </label>
  )
}

export function ColorPickerDialog() {
  const request = useApp((s) => s.picker)!
  const original = request.color
  const [color, setColorState] = useState<Color>(() => fromRgb(original))
  const [mode, setMode] = useState<Mode>('H')
  const [web, setWeb] = useState(false)
  const [hex, setHex] = useState<string | null>(null)
  const fieldRef = useRef<HTMLDivElement>(null)
  const stripRef = useRef<HTMLDivElement>(null)
  const setColor = (c: Color) => {
    const next = web ? fromRgb(webSafe(c.rgb), c.hsb[0]) : c
    setColorState(next)
    if (request.live) request.pick(next.rgb)
  }
  const ok = () => {
    store.set({ picker: null })
    request.pick(color.rgb)
  }
  const cancel = () => {
    store.set({ picker: null })
    if (request.live) request.pick(original)
  }
  const latest = useRef({ ok, cancel })
  latest.current = { ok, cancel }
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.isComposing) return
      if (e.key === 'Enter') {
        e.preventDefault()
        setTimeout(() => latest.current.ok(), 0)
      } else if (e.key === 'Escape') {
        e.preventDefault()
        latest.current.cancel()
      }
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
  const fixed = valueOf(color, mode)
  const [ax, ay] = AXES[mode]
  const fieldKey = mode === 'H' ? `${mode}:${fixed}` : `${mode}:${fixed}:${color.rgb.join()}:${color.lab.map((v) => v.toFixed(1)).join()}`
  const field = useMemo(() => paint(SIZE, SIZE, (fx, fy) => fieldColor(color, mode, fx, fy).rgb), [fieldKey, web])
  const stripKey = mode === 'H' ? 'H' : `${mode}:${color.rgb.join()}:${color.hsb[0].toFixed(1)}`
  const strip = useMemo(() => paint(STRIP, SIZE, (_fx, fy) => stripColor(color, mode, fy).rgb), [stripKey])
  const mx = fraction(ax, valueOf(color, ax)) * SIZE
  const my = (1 - fraction(ay, valueOf(color, ay))) * SIZE
  const sy = (1 - fraction(mode, fixed)) * SIZE
  const [h, s, v] = color.hsb
  const [l, a, b] = color.lab
  const cmyk = rgbToCmyk(color.rgb)
  const num = (label: string, value: number, min: number, max: number, set: (v: number) => void, unit?: string) => (
    <NumberField label={label} value={Math.round(value)} min={min} max={max} live onChange={set} width={52} {...(unit ? { unit } : {})} />
  )
  const gamut = labInGamut(l, a, b)
  return (
    <div className="dialog-backdrop picker-backdrop">
      <div className="dialog color-picker" role="dialog" aria-modal="true" aria-label={`Color Picker (${request.title})`}>
        <div className="dialog-title">Color Picker ({request.title})</div>
        <div className="picker-body">
          <div className="picker-left">
            <div className="picker-pads">
              <div
                className="picker-field"
                ref={fieldRef}
                role="slider"
                aria-label={`${ax} and ${ay}`}
                aria-valuenow={Math.round(valueOf(color, ax))}
                onPointerDown={(e) => dragWithin(fieldRef.current, e, (fx, fy) => setColor(fieldColor(color, mode, fx, fy)))}
              >
                <ImageCanvas width={SIZE} height={SIZE} data={field} />
                <div className={color.hsb[2] > 0.6 && color.hsb[1] < 0.5 ? 'picker-ring dark' : 'picker-ring'} style={{ left: mx - 6, top: my - 6 }} />
              </div>
              <div
                className="picker-strip"
                ref={stripRef}
                role="slider"
                aria-label={mode === 'Bv' ? 'Brightness' : mode}
                aria-valuenow={Math.round(fixed)}
                onPointerDown={(e) => dragWithin(stripRef.current, e, (_fx, fy) => setColor(withValues(color, { [mode]: lerp(mode, 1 - fy) })))}
              >
                <ImageCanvas width={STRIP} height={SIZE} data={strip} />
                <div className="picker-strip-mark left" style={{ top: sy - 5 }} />
                <div className="picker-strip-mark right" style={{ top: sy - 5 }} />
              </div>
            </div>
            <Check
              label="Only Web Colors"
              checked={web}
              onChange={(w) => {
                setWeb(w)
                if (w) setColorState(fromRgb(webSafe(color.rgb), h))
              }}
            />
          </div>
          <div className="picker-side">
            <div className="picker-top">
              <div className="picker-compare">
                <span className="picker-caption">new</span>
                <span className="picker-new" style={{ background: rgbToHex(color.rgb) }} />
                <span
                  className="picker-old"
                  style={{ background: rgbToHex(original) }}
                  title="Click to restore"
                  onPointerUp={() => setColor(fromRgb(original))}
                />
                <span className="picker-caption">current</span>
                {!gamut ? (
                  <span className="picker-gamut" title="Not in the sRGB gamut; the nearest color is used" aria-label="Out of gamut">
                    ⚠
                  </span>
                ) : null}
              </div>
              <div className="picker-buttons">
                <button className="primary" onPointerUp={ok}>
                  OK
                </button>
                <button onPointerUp={cancel}>Cancel</button>
                <button disabled title="Swatches are built in for now">
                  Add to Swatches
                </button>
                <button disabled>Color Libraries</button>
              </div>
            </div>
            <div className="picker-values">
              <div className="picker-col">
                <Radio mode="H" current={mode} onPick={setMode} label="H:" />
                {num('Hue', h, 0, 360, (x) => setColor(fromHsb(x % 360, s, v)), '°')}
                <Radio mode="S" current={mode} onPick={setMode} label="S:" />
                {num('Saturation', s * 100, 0, 100, (x) => setColor(fromHsb(h, x / 100, v)), '%')}
                <Radio mode="Bv" current={mode} onPick={setMode} label="B:" />
                {num('Brightness', v * 100, 0, 100, (x) => setColor(fromHsb(h, s, x / 100)), '%')}
                <span className="picker-gap" />
                <span className="picker-gap" />
                <Radio mode="R" current={mode} onPick={setMode} label="R:" />
                {num('Red', color.rgb[0], 0, 255, (x) => setColor(withValues(color, { R: x })))}
                <Radio mode="G" current={mode} onPick={setMode} label="G:" />
                {num('Green', color.rgb[1], 0, 255, (x) => setColor(withValues(color, { G: x })))}
                <Radio mode="B" current={mode} onPick={setMode} label="B:" />
                {num('Blue', color.rgb[2], 0, 255, (x) => setColor(withValues(color, { B: x })))}
              </div>
              <div className="picker-col">
                <Radio mode="L" current={mode} onPick={setMode} label="L:" />
                {num('L', l, 0, 100, (x) => setColor(fromLab(x, a, b, h)))}
                <Radio mode="a" current={mode} onPick={setMode} label="a:" />
                {num('a', a, -128, 127, (x) => setColor(fromLab(l, x, b, h)))}
                <Radio mode="b" current={mode} onPick={setMode} label="b:" />
                {num('b', b, -128, 127, (x) => setColor(fromLab(l, a, x, h)))}
                <span className="picker-gap" />
                <span className="picker-gap" />
                <span className="picker-label" title="Naive conversion; no CMYK working profile">
                  C:
                </span>
                {num('Cyan', cmyk[0] * 100, 0, 100, (x) => setColor(fromRgb(cmykToRgb(x / 100, cmyk[1], cmyk[2], cmyk[3]), h)), '%')}
                <span className="picker-label">M:</span>
                {num('Magenta', cmyk[1] * 100, 0, 100, (x) => setColor(fromRgb(cmykToRgb(cmyk[0], x / 100, cmyk[2], cmyk[3]), h)), '%')}
                <span className="picker-label">Y:</span>
                {num('Yellow', cmyk[2] * 100, 0, 100, (x) => setColor(fromRgb(cmykToRgb(cmyk[0], cmyk[1], x / 100, cmyk[3]), h)), '%')}
                <span className="picker-label">K:</span>
                {num('Black', cmyk[3] * 100, 0, 100, (x) => setColor(fromRgb(cmykToRgb(cmyk[0], cmyk[1], cmyk[2], x / 100), h)), '%')}
              </div>
            </div>
            <div className="picker-hex">
              <span className="picker-label">#</span>
              <input
                aria-label="Hexadecimal color"
                value={hex ?? rgbToHex(color.rgb).slice(1).toUpperCase()}
                onFocus={(e) => e.currentTarget.select()}
                onChange={(e) => {
                  setHex(e.target.value)
                  const c = parseHex(e.target.value)
                  if (c) setColor(fromRgb(c, h))
                }}
                onBlur={() => setHex(null)}
              />
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

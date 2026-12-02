import { useEffect, useRef, useState } from 'react'
import { HUE_RANGE_DEFAULTS, HUE_RANGES, hueRangeWeight, RANGE_ENDS, rangeBounds, type HueRangeName } from '../../model/adjustments.ts'
import { rgbToHsv } from '../../model/color.ts'
import { useApp } from '../../state/store.ts'
import type { Adjustment } from '../../model/types.ts'
import { Check, Dropdown, Field } from './widgets.tsx'
import { dragSession } from './drag.ts'
import { SliderField, type AdjustControlsProps } from './adjustShared.tsx'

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

export function HueSaturationControls(props: AdjustControlsProps) {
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

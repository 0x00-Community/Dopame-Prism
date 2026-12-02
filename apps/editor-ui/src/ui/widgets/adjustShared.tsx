import { useEffect, useRef } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp } from '../../state/store.ts'
import type { Adjustment, ToneChannel } from '../../model/types.ts'
import { Field, Icon, Slider } from './widgets.tsx'

export interface AdjustControlsProps {
  readonly adj: Adjustment
  readonly onChange: (adj: Adjustment) => void
  readonly onCommit?: (adj: Adjustment) => void
  readonly bins: actions.ChannelBins | null
  readonly width?: number
}

export type ToneTarget = 'rgb' | ToneChannel
export type Rgb3 = readonly [number, number, number]
export type Point = [number, number]

export const TONE_TARGETS: ReadonlyArray<{ id: ToneTarget; label: string }> = [
  { id: 'rgb', label: 'RGB' },
  { id: 'red', label: 'Red' },
  { id: 'green', label: 'Green' },
  { id: 'blue', label: 'Blue' },
]

export const CHANNEL_INK: Readonly<Record<ToneChannel, string>> = { red: '#e0574f', green: '#4fc45a', blue: '#5288f2' }
export const CHANNEL_FILL: Readonly<Record<ToneChannel, string>> = { red: '#6a3431', green: '#2f5a33', blue: '#30466e' }

export const binsOf = (bins: actions.ChannelBins | null, target: ToneTarget): Uint32Array | null =>
  !bins ? null : target === 'rgb' ? bins.l : target === 'red' ? bins.r : target === 'green' ? bins.g : bins.b

export function histTop(bins: Uint32Array): number {
  const inner = [...bins.subarray(1, 255)].sort((a, b) => a - b)
  return Math.max(1, inner[Math.floor(inner.length * 0.995)] ?? 1)
}

export const lumaOf = (c: Rgb3) => Math.round(0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2])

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

const PICKS = [
  { id: 'black', title: 'Sample in image to set black point' },
  { id: 'gray', title: 'Sample in image to set gray point' },
  { id: 'white', title: 'Sample in image to set white point' },
] as const

export function PickerTools({ onPick }: { onPick: (mode: actions.AdjustPick, rgb: Rgb3) => void }) {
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

export function SliderField({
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

export const hex = (r: number, g: number, b: number) => `rgb(${r}, ${g}, ${b})`

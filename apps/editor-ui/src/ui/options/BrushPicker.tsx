import { useEffect, useRef, useState } from 'react'
import * as actions from '../../core/actions.ts'
import { Field, Icon, ImageCanvas, Slider } from '../widgets.tsx'

// The brush tip as the worker draws one dab (protocol §5), grey on light.
function tipPixels(n: number, b: { hardness: number; angle: number; roundness: number }): Uint8ClampedArray {
  const data = new Uint8ClampedArray(n * n * 4)
  const r = n / 2 - 2
  const inner = Math.min(b.hardness, Math.max(0, 1 - 1 / r))
  const a = (b.angle * Math.PI) / 180
  const cs = Math.cos(a)
  const sn = Math.sin(a)
  for (let y = 0; y < n; y++) {
    for (let x = 0; x < n; x++) {
      const dx = x + 0.5 - n / 2
      const dy = y + 0.5 - n / 2
      const u = dx * cs - dy * sn
      const v = (dx * sn + dy * cs) / b.roundness
      const d = Math.hypot(u, v) / r
      const t = (d - inner) / (1 - inner)
      const k = d >= 1 ? 0 : d <= inner ? 1 : 1 - t * t * (3 - 2 * t)
      const i = (y * n + x) * 4
      const g = 235 - k * 235
      data[i] = data[i + 1] = data[i + 2] = g
      data[i + 3] = 255
    }
  }
  return data
}

// Photoshop's Brush Preset picker: Size, Hardness and the tip's Angle / Roundness,
// plus Spacing (from the Brush Settings panel).
export function BrushPicker({ brush }: { brush: { size: number; hardness: number; angle: number; roundness: number; spacing: number } }) {
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  useEffect(() => {
    if (!open) return
    const close = (e: PointerEvent) => {
      if (ref.current && !ref.current.contains(e.target as Node)) setOpen(false)
    }
    window.addEventListener('pointerdown', close)
    return () => window.removeEventListener('pointerdown', close)
  }, [open])
  return (
    <span className="brush-picker" ref={ref}>
      <span className={open ? 'brush-preview open' : 'brush-preview'} title="Click to open the Brush Preset picker" onPointerDown={() => setOpen(!open)}>
        <ImageCanvas width={22} height={22} data={tipPixels(22, brush)} />
        <span className="mono">{brush.size}</span>
        <Icon name="chevronDown" size={10} />
      </span>
      {open ? (
        <div className="brush-popover">
          <div className="brush-popover-tip">
            <ImageCanvas width={96} height={96} data={tipPixels(96, brush)} />
          </div>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={150} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={150} />
          </Field>
          <Field label="Angle:">
            <Slider value={brush.angle} min={-180} max={180} format={(v) => `${v}°`} onChange={(v) => actions.adjustBrush({ angle: v })} width={150} />
          </Field>
          <Field label="Roundness:">
            <Slider value={Math.round(brush.roundness * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ roundness: v / 100 })} width={150} />
          </Field>
          <Field label="Spacing:">
            <Slider value={Math.round(brush.spacing * 100)} min={1} max={1000} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ spacing: v / 100 })} width={150} />
          </Field>
        </div>
      ) : null}
    </span>
  )
}

import { useSticky } from '../../hooks/sticky.ts'
import type { FilterPreview } from '../../../model/types.ts'
import { Field, Slider } from '../../widgets/widgets.tsx'
import { close, useCancel, useEnter } from '../frame.tsx'
import { FilterDialog, useWorkerPreview } from './shared.tsx'

export function ColorHalftoneDialog() {
  const s = useSticky()
  const [radius, setRadius] = s(8)
  const [c1, setC1] = s(108)
  const [c2, setC2] = s(162)
  const [c3, setC3] = s(90)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'color_halftone', radius, screen: [c1, c2, c3] }
  const ok = useWorkerPreview(filter, preview)
  useEnter(ok)
  useCancel(close)
  const angle = (label: string, value: number, set: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={-360} max={360} format={(v) => `${v}°`} onChange={set} width={200} />
    </Field>
  )
  return (
    <FilterDialog title="Color Halftone" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Max. Radius:">
        <Slider value={radius} min={4} max={127} format={(v) => `${v} Pixels`} onChange={setRadius} width={200} />
      </Field>
      <span className="dialog-section">Screen Angles (Degrees)</span>
      {angle('Channel 1:', c1, setC1)}
      {angle('Channel 2:', c2, setC2)}
      {angle('Channel 3:', c3, setC3)}
    </FilterDialog>
  )
}

export function OilPaintDialog() {
  const s = useSticky()
  const [stylization, setStylization] = s(2.5)
  const [cleanliness, setCleanliness] = s(5)
  const [shine, setShine] = s(1)
  const [angle, setAngle] = s(-60)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'oil_paint', radius: 1, oil: { stylization, cleanliness, shine, angle } }
  const ok = useWorkerPreview(filter, preview, true, 300)
  useEnter(ok)
  useCancel(close)
  const row = (label: string, value: number, min: number, max: number, step: number, set: (v: number) => void, unit = '') => (
    <Field label={label}>
      <Slider value={value} min={min} max={max} step={step} format={(v) => `${step < 1 ? v.toFixed(1) : v}${unit}`} onChange={set} width={200} />
    </Field>
  )
  return (
    <FilterDialog title="Oil Paint" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="dialog-section">Brush</span>
      {row('Stylization:', stylization, 0.1, 10, 0.1, setStylization)}
      {row('Cleanliness:', cleanliness, 0, 10, 0.1, setCleanliness)}
      <span className="dialog-section">Lighting</span>
      {row('Angle:', angle, -180, 180, 1, setAngle, '°')}
      {row('Shine:', shine, 0, 10, 0.1, setShine)}
    </FilterDialog>
  )
}

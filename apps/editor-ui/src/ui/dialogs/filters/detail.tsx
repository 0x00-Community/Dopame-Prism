import { useSticky } from '../../hooks/sticky.ts'
import type { FilterPreview, SmartSharpen } from '../../../model/types.ts'
import { Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { close, useCancel, useEnter } from '../frame.tsx'
import { FilterDialog, useWorkerPreview } from './shared.tsx'

const REMOVE: readonly { id: SmartSharpen['remove']; label: string }[] = [
  { id: 'gaussian', label: 'Gaussian Blur' },
  { id: 'lens', label: 'Lens Blur' },
  { id: 'motion', label: 'Motion Blur' },
]

export function SmartSharpenDialog() {
  const s = useSticky()
  const [amount, setAmount] = s(200)
  const [radius, setRadius] = s(1)
  const [reduceNoise, setReduceNoise] = s(10)
  const [remove, setRemove] = s<SmartSharpen['remove']>('lens')
  const [angle, setAngle] = s(0)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'smart_sharpen', radius: 1, smart: { amount, radius, reduceNoise, remove, angle } }
  const ok = useWorkerPreview(filter, preview, amount > 0)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Smart Sharpen" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={amount} min={0} max={500} format={(v) => `${v}%`} onChange={setAmount} width={220} />
      </Field>
      <Field label="Radius:">
        <Slider value={radius} min={0.1} max={64} step={0.1} format={(v) => `${v.toFixed(1)} px`} onChange={setRadius} width={220} />
      </Field>
      <Field label="Reduce Noise:">
        <Slider value={reduceNoise} min={0} max={100} format={(v) => `${v}%`} onChange={setReduceNoise} width={220} />
      </Field>
      <Field label="Remove:">
        <Dropdown<SmartSharpen['remove']> value={remove} options={REMOVE} width={150} onChange={setRemove} />
      </Field>
      {remove === 'motion' && (
        <Field label="Angle:">
          <Slider value={angle} min={-180} max={180} format={(v) => `${v}°`} onChange={setAngle} width={220} />
        </Field>
      )}
    </FilterDialog>
  )
}

export function ReduceNoiseDialog() {
  const s = useSticky()
  const [strength, setStrength] = s(6)
  const [preserve, setPreserve] = s(60)
  const [color, setColor] = s(45)
  const [sharpen, setSharpen] = s(25)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'reduce_noise', radius: 1, denoise: { strength, preserve, color, sharpen } }
  const ok = useWorkerPreview(filter, preview, strength > 0 || color > 0 || sharpen > 0)
  useEnter(ok)
  useCancel(close)
  const row = (label: string, value: number, max: number, unit: string, set: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={0} max={max} format={(v) => `${v}${unit}`} onChange={set} width={220} />
    </Field>
  )
  return (
    <FilterDialog title="Reduce Noise" preview={preview} setPreview={setPreview} ok={ok}>
      {row('Strength:', strength, 10, '', setStrength)}
      {row('Preserve Details:', preserve, 100, '%', setPreserve)}
      {row('Reduce Color Noise:', color, 100, '%', setColor)}
      {row('Sharpen Details:', sharpen, 100, '%', setSharpen)}
    </FilterDialog>
  )
}

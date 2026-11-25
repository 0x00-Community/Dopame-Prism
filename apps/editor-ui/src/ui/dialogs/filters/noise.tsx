import type { FilterPreview } from '../../../model/types.ts'
import { Check, Field, Slider } from '../../widgets/widgets.tsx'
import { useEnter, close } from '../frame.tsx'
import { useFilterPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'

export function MedianDialog() {
  const s = useSticky()
  const [radius, setRadius] = s(2)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'median', radius }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Median" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={1} max={100} format={(v) => `${v} px`} onChange={setRadius} width={240} />
      </Field>
    </FilterDialog>
  )
}

export function DustScratchesDialog() {
  const s = useSticky()
  const [radius, setRadius] = s(1)
  const [threshold, setThreshold] = s(0)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'dust_scratches', radius, threshold }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Dust & Scratches" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={1} max={100} format={(v) => `${v} px`} onChange={setRadius} width={240} />
      </Field>
      <Field label="Threshold:">
        <Slider value={threshold} min={0} max={255} format={(v) => `${v} levels`} onChange={setThreshold} width={240} />
      </Field>
    </FilterDialog>
  )
}

export function AddNoiseDialog() {
  const s = useSticky()
  const [amount, setAmount] = s(12.5)
  const [gaussian, setGaussian] = s(false)
  const [mono, setMono] = s(false)
  const [seed] = s(() => Math.floor(Math.random() * 2 ** 31))
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'add_noise', radius: 1, amount: amount / 100, distribution: gaussian ? 'gaussian' : 'uniform', monochromatic: mono, seed }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Add Noise</div>
        <div className="dialog-body column adjust">
          <Field label="Amount:">
            <Slider value={amount} min={0.1} max={400} step={0.1} format={(v) => `${v.toFixed(1)}%`} onChange={setAmount} width={220} />
          </Field>
          <span className="muted">Distribution</span>
          <Check label="Uniform" checked={!gaussian} onChange={() => setGaussian(false)} />
          <Check label="Gaussian" checked={gaussian} onChange={() => setGaussian(true)} />
          <Check label="Monochromatic" checked={mono} onChange={setMono} />
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

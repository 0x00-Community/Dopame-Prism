import type { FilterPreview } from '../../../core/types.ts'
import { Check, Field, Slider } from '../../widgets.tsx'
import { useEnter, close } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, RadiusField, FilterDialog } from './shared.tsx'
import { useSticky } from '../../../core/sticky.ts'

export function GaussianBlurDialog() {
  const s = useSticky()
  const [text, setText] = s('1.0')
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'gaussian_blur', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 1) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Gaussian Blur</div>
        <div className="dialog-body column adjust">
          <RadiusField text={text} onText={setText} fallback={1} />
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

export function BoxBlurDialog() {
  const s = useSticky()
  const [radius, setRadius] = s(10)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'box_blur', radius }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Box Blur</div>
        <div className="dialog-body column adjust">
          <Field label="Radius:">
            <Slider value={radius} min={1} max={200} format={(v) => `${v} px`} onChange={setRadius} width={220} />
          </Field>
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

export function MotionBlurDialog() {
  const s = useSticky()
  const [angle, setAngle] = s(0)
  const [distance, setDistance] = s(10)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'motion_blur', radius: 1, angle, distance }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Motion Blur</div>
        <div className="dialog-body column adjust">
          <Field label="Angle:">
            <Slider value={angle} min={-90} max={90} format={(v) => `${v}°`} onChange={setAngle} width={220} />
          </Field>
          <Field label="Distance:">
            <Slider value={distance} min={1} max={500} format={(v) => `${v} px`} onChange={setDistance} width={220} />
          </Field>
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

export function SurfaceBlurDialog() {
  const s = useSticky()
  const [radius, setRadius] = s(5)
  const [threshold, setThreshold] = s(15)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'surface_blur', radius, threshold }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Surface Blur" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={1} max={100} format={(v) => `${v} px`} onChange={setRadius} width={240} />
      </Field>
      <Field label="Threshold:">
        <Slider value={threshold} min={2} max={255} format={(v) => `${v} levels`} onChange={setThreshold} width={240} />
      </Field>
    </FilterDialog>
  )
}

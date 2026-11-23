import { useState } from 'react'
import type { FilterPreview } from '../../../core/types.ts'
import { Check, Field, Slider } from '../../widgets.tsx'
import { useEnter, close } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, RadiusField } from './shared.tsx'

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

// Filter > Blur > Box Blur (protocol §5.11): the mean over a (2r + 1)² square.
export function BoxBlurDialog() {
  const [radius, setRadius] = useState(10)
  const [preview, setPreview] = useState(true)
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

// Filter > Blur > Motion Blur (protocol §5.11): the mean along a line.
export function MotionBlurDialog() {
  const [angle, setAngle] = useState(0)
  const [distance, setDistance] = useState(10)
  const [preview, setPreview] = useState(true)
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

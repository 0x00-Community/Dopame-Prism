import type { PointerEvent as ReactPointerEvent } from 'react'
import type { FilterPreview, RadialBlur } from '../../../core/types.ts'
import { Check, Field, Slider } from '../../widgets.tsx'
import { useEnter, useCancel, close, Radios } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, useWorkerPreview, RadiusField, FilterDialog } from './shared.tsx'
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

const RADIAL_DEFAULT: RadialBlur = { amount: 10, method: 'spin', quality: 'good', x: 0.5, y: 0.5 }
const CENTER_BOX = 112

function BlurCenter({ value, onChange }: { value: RadialBlur; onChange: (x: number, y: number) => void }) {
  const cx = value.x * CENTER_BOX
  const cy = value.y * CENTER_BOX
  const place = (e: ReactPointerEvent<SVGSVGElement>) => {
    const r = e.currentTarget.getBoundingClientRect()
    const clamp = (v: number) => Math.round(Math.min(1, Math.max(0, v)) * 100) / 100
    onChange(clamp((e.clientX - r.left) / r.width), clamp((e.clientY - r.top) / r.height))
  }
  const lines =
    value.method === 'zoom'
      ? Array.from({ length: 24 }, (_, i) => {
          const a = (i / 24) * Math.PI * 2
          return <line key={i} x1={cx} y1={cy} x2={cx + Math.cos(a) * CENTER_BOX * 1.5} y2={cy + Math.sin(a) * CENTER_BOX * 1.5} />
        })
      : Array.from({ length: 10 }, (_, i) => <circle key={i} cx={cx} cy={cy} r={(i + 1) * 9} fill="none" />)
  return (
    <svg
      className="radial-center"
      width={CENTER_BOX}
      height={CENTER_BOX}
      viewBox={`0 0 ${CENTER_BOX} ${CENTER_BOX}`}
      onPointerDown={(e) => {
        e.currentTarget.setPointerCapture(e.pointerId)
        place(e)
      }}
      onPointerMove={(e) => {
        if (e.buttons & 1) place(e)
      }}
    >
      {lines}
    </svg>
  )
}

export function RadialBlurDialog() {
  const s = useSticky()
  const [radial, setRadial] = s<RadialBlur>(RADIAL_DEFAULT)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'radial_blur', radius: 1, radial }
  const ok = useWorkerPreview(filter, preview, true, 300)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Radial Blur" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={radial.amount} min={1} max={100} format={(v) => `${v}`} onChange={(amount) => setRadial({ ...radial, amount })} width={200} />
      </Field>
      <div className="radial-options">
        <div>
          <span className="dialog-section">Blur Method</span>
          <Radios
            value={radial.method}
            options={[
              { id: 'spin', label: 'Spin' },
              { id: 'zoom', label: 'Zoom' },
            ]}
            onChange={(method) => setRadial({ ...radial, method })}
          />
          <span className="dialog-section">Quality</span>
          <Radios
            value={radial.quality}
            options={[
              { id: 'draft', label: 'Draft' },
              { id: 'good', label: 'Good' },
              { id: 'best', label: 'Best' },
            ]}
            onChange={(quality) => setRadial({ ...radial, quality })}
          />
        </div>
        <div>
          <span className="dialog-section">Blur Center</span>
          <BlurCenter value={radial} onChange={(x, y) => setRadial({ ...radial, x, y })} />
        </div>
      </div>
    </FilterDialog>
  )
}

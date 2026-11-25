import type { PointerEvent as ReactPointerEvent } from 'react'
import type { FilterPreview, LensBlur, RadialBlur, SmartBlur } from '../../../model/types.ts'
import { Check, Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { useEnter, useCancel, close, Radios } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, useWorkerPreview, RadiusField, FilterDialog } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'
import { allShapes, fitShape } from '../../../state/presets/customShapes.ts'
import { store, useApp } from '../../../state/store.ts'
import { ShapeGrid } from '../../widgets/shapeGrid.tsx'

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

const SMART_DEFAULT: SmartBlur = { threshold: 25, quality: 'high', mode: 'normal' }

export function SmartBlurDialog() {
  const s = useSticky()
  const [radius, setRadius] = s(3)
  const [blur, setBlur] = s<SmartBlur>(SMART_DEFAULT)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'smart_blur', radius, smartBlur: blur }
  const ok = useWorkerPreview(filter, preview, true, 250)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Smart Blur" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="dialog-section">Options</span>
      <Field label="Radius:">
        <Slider value={radius} min={0.1} max={100} step={0.1} format={(v) => v.toFixed(1)} onChange={setRadius} width={200} />
      </Field>
      <Field label="Threshold:">
        <Slider
          value={blur.threshold}
          min={0.1}
          max={100}
          step={0.1}
          format={(v) => v.toFixed(1)}
          onChange={(threshold) => setBlur({ ...blur, threshold })}
          width={200}
        />
      </Field>
      <Field label="Quality:">
        <Dropdown<SmartBlur['quality']>
          value={blur.quality}
          options={[
            { id: 'low', label: 'Low' },
            { id: 'medium', label: 'Medium' },
            { id: 'high', label: 'High' },
          ]}
          width={140}
          onChange={(quality) => setBlur({ ...blur, quality })}
        />
      </Field>
      <Field label="Mode:">
        <Dropdown<SmartBlur['mode']>
          value={blur.mode}
          options={[
            { id: 'normal', label: 'Normal' },
            { id: 'edge_only', label: 'Edge Only' },
            { id: 'overlay_edge', label: 'Overlay Edge' },
          ]}
          width={140}
          onChange={(mode) => setBlur({ ...blur, mode })}
        />
      </Field>
    </FilterDialog>
  )
}

const LENS_DEFAULT: LensBlur = {
  depth: 'none',
  focal: 0,
  invert: false,
  blades: 6,
  radius: 15,
  curvature: 0,
  rotation: 0,
  brightness: 0,
  threshold: 255,
  noise: 0,
}
const IRIS_SHAPES = ['Triangle (3)', 'Square (4)', 'Pentagon (5)', 'Hexagon (6)', 'Heptagon (7)', 'Octagon (8)']

export function LensBlurDialog() {
  const s = useSticky()
  const [lens, setLens] = s<LensBlur>(LENS_DEFAULT)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'lens_blur', radius: 1, lensBlur: lens }
  const ok = useWorkerPreview(filter, preview, true, 300)
  useEnter(ok)
  useCancel(close)
  const set = (patch: Partial<LensBlur>) => setLens({ ...lens, ...patch })
  const row = (label: string, value: number, min: number, max: number, key: keyof LensBlur) => (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}`} onChange={(v) => set({ [key]: v } as Partial<LensBlur>)} width={200} />
    </Field>
  )
  return (
    <FilterDialog title="Lens Blur" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="dialog-section">Depth Map</span>
      <Field label="Source:">
        <Dropdown<LensBlur['depth']>
          value={lens.depth}
          options={[
            { id: 'none', label: 'None' },
            { id: 'transparency', label: 'Transparency' },
            { id: 'mask', label: 'Layer Mask' },
          ]}
          width={180}
          onChange={(depth) => set({ depth })}
        />
      </Field>
      {row('Blur Focal Distance:', lens.focal, 0, 255, 'focal')}
      <Check label="Invert" checked={lens.invert} onChange={(invert) => set({ invert })} />
      <span className="dialog-section">Iris</span>
      <Field label="Shape:">
        <Dropdown<string>
          value={String(lens.blades)}
          options={IRIS_SHAPES.map((label, k) => ({ id: String(k + 3), label }))}
          width={180}
          onChange={(v) => set({ blades: Number(v) })}
        />
      </Field>
      {row('Radius:', lens.radius, 0, 100, 'radius')}
      {row('Blade Curvature:', lens.curvature, 0, 100, 'curvature')}
      {row('Rotation:', lens.rotation, 0, 360, 'rotation')}
      <span className="dialog-section">Specular Highlights</span>
      {row('Brightness:', lens.brightness, 0, 100, 'brightness')}
      {row('Threshold:', lens.threshold, 0, 255, 'threshold')}
      <span className="dialog-section">Noise</span>
      {row('Amount:', lens.noise, 0, 100, 'noise')}
    </FilterDialog>
  )
}

export function ShapeBlurDialog() {
  const user = useApp((st) => st.userShapes)
  const s = useSticky()
  const [radius, setRadius] = s(10)
  const [shapeId, setShapeId] = s(() => store.state.customShape)
  const [preview, setPreview] = s(true)
  const shapes = allShapes(user)
  const shape = shapes.find((x) => x.id === shapeId) ?? shapes[0]!
  const d = 2 * radius + 1
  const w = shape.aspect >= 1 ? d : d * shape.aspect
  const h = shape.aspect >= 1 ? d / shape.aspect : d
  const kernel = fitShape(shape, { x: (d - w) / 2, y: (d - h) / 2, w, h })
  const filter: FilterPreview = { kind: 'shape_blur', radius, shapeKernel: kernel }
  const ok = useWorkerPreview(filter, preview, true, 250)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Shape Blur" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={5} max={1000} format={(v) => `${v} px`} onChange={setRadius} width={240} />
      </Field>
      <span className="dialog-section">Shape</span>
      <ShapeGrid shapes={shapes} current={shape.id} className="shape-grid dialog-shapes" onPick={(picked) => setShapeId(picked.id)} />
    </FilterDialog>
  )
}

import { useEffect, useState } from 'react'
import { useApp, useDoc } from '../../../state/store.ts'
import type { FilterPreview, FlameSpec, FrameSpec, LensType, LightingSpec, TreeSpec } from '../../../model/types.ts'
import { pathOf } from '../../../model/paths.ts'
import { Check, ColorField, Dropdown, Field, ImageCanvas, Slider } from '../../widgets/widgets.tsx'
import { close, useCancel, useEnter } from '../frame.tsx'
import { useFilterPreview, useWorkerPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'

export function FibersDialog() {
  const s = useSticky()
  const [variance, setVariance] = s(16)
  const [strength, setStrength] = s(4)
  const [seed, setSeed] = s(() => Math.floor(Math.random() * 2 ** 31))
  const [preview, setPreview] = s(true)
  const foreground = useApp((s) => s.fg)
  const background = useApp((s) => s.bg)
  const filter: FilterPreview = { kind: 'fibers', radius: 1, variance, strength, seed, foreground, background }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Fibers" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Variance:">
        <Slider value={variance} min={1} max={64} format={(v) => `${v}`} onChange={setVariance} width={220} />
      </Field>
      <Field label="Strength:">
        <Slider value={strength} min={1} max={64} format={(v) => `${v}`} onChange={setStrength} width={220} />
      </Field>
      <button onPointerUp={() => setSeed(Math.floor(Math.random() * 2 ** 31))}>Randomize</button>
    </FilterDialog>
  )
}

const LENSES: readonly { id: LensType; label: string }[] = [
  { id: 'zoom', label: '50-300mm Zoom' },
  { id: 'prime35', label: '35mm Prime' },
  { id: 'prime105', label: '105mm Prime' },
  { id: 'movie', label: 'Movie Prime' },
]

const THUMB = 240

type CompositeThumb = { readonly data: Uint8ClampedArray; readonly w: number; readonly h: number }

export function useCompositeThumb(): CompositeThumb | null {
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const [thumb, setThumb] = useState<CompositeThumb | null>(null)
  useEffect(() => {
    if (!doc) return
    let level = 0
    while (level < 4 && Math.max(w, h) / 2 ** level > THUMB) level++
    const lw = Math.ceil(w / 2 ** level)
    const lh = Math.ceil(h / 2 ** level)
    void doc.readComposite({ x: 0, y: 0, w: lw, h: lh }, level, true).then((rgba) => setThumb({ data: new Uint8ClampedArray(rgba), w: lw, h: lh }))
  }, [doc])
  return thumb
}

export function LensFlareDialog() {
  const s = useSticky()
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const [x, setX] = s(Math.round(w * 0.3))
  const [y, setY] = s(Math.round(h * 0.3))
  const [brightness, setBrightness] = s(100)
  const [lens, setLens] = s<LensType>('zoom')
  const [preview, setPreview] = s(true)
  const thumb = useCompositeThumb()
  const filter: FilterPreview = { kind: 'lens_flare', radius: 1, flare: { x, y, brightness, lens } }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  const k = thumb ? Math.min(THUMB / thumb.w, THUMB / thumb.h) : 1
  return (
    <FilterDialog title="Lens Flare" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="muted">Flare Center</span>
      {thumb ? (
        <span
          className="flare-thumb"
          style={{ width: thumb.w * k, height: thumb.h * k }}
          onPointerDown={(e) => {
            const r = e.currentTarget.getBoundingClientRect()
            setX(Math.round(((e.clientX - r.left) / r.width) * w))
            setY(Math.round(((e.clientY - r.top) / r.height) * h))
          }}
        >
          <ImageCanvas width={thumb.w} height={thumb.h} data={thumb.data} />
          <span className="flare-cross" style={{ left: (x / w) * thumb.w * k, top: (y / h) * thumb.h * k }} />
        </span>
      ) : null}
      <Field label="Brightness:">
        <Slider value={brightness} min={10} max={300} format={(v) => `${v}%`} onChange={setBrightness} width={200} />
      </Field>
      <span className="muted">Lens Type</span>
      {LENSES.map((l) => (
        <Check key={l.id} label={l.label} checked={lens === l.id} onChange={() => setLens(l.id)} />
      ))}
    </FilterDialog>
  )
}

const LIGHTS: readonly { id: LightingSpec['light']; label: string }[] = [
  { id: 'spot', label: 'Spot' },
  { id: 'point', label: 'Point' },
  { id: 'infinite', label: 'Infinite' },
]

const TEXTURES: readonly { id: LightingSpec['texture']; label: string }[] = [
  { id: 'none', label: 'None' },
  { id: 'red', label: 'Red' },
  { id: 'green', label: 'Green' },
  { id: 'blue', label: 'Blue' },
  { id: 'transparency', label: 'Transparency' },
]

export const DEFAULT_LIGHTING: LightingSpec = {
  light: 'spot',
  x: 0.5,
  y: 0.5,
  angle: -45,
  radius: 0.35,
  intensity: 35,
  hotspot: 50,
  color: [255, 255, 255],
  colorize: [255, 255, 255],
  exposure: 0,
  gloss: 0,
  metallic: 0,
  ambience: 8,
  texture: 'none',
  height: 1,
}

function LightPad({ spec, thumb, onChange }: { spec: LightingSpec; thumb: CompositeThumb; onChange: (s: LightingSpec) => void }) {
  const k = Math.min(THUMB / thumb.w, THUMB / thumb.h)
  const pw = thumb.w * k
  const ph = thumb.h * k
  const scale = Math.max(pw, ph)
  const cx = spec.x * pw
  const cy = spec.y * ph
  const a = (spec.angle * Math.PI) / 180
  const reach = spec.radius * scale
  const hx = cx + Math.cos(a) * reach
  const hy = cy - Math.sin(a) * reach
  return (
    <span
      className="flare-thumb light-pad"
      style={{ width: pw, height: ph }}
      role="group"
      aria-label="Light position"
      onPointerDown={(e) => {
        const box = e.currentTarget.getBoundingClientRect()
        const local = (ev: { clientX: number; clientY: number }) => [((ev.clientX - box.left) / box.width) * pw, ((ev.clientY - box.top) / box.height) * ph] as const
        const [px, py] = local(e)
        const onHandle = spec.light !== 'point' && Math.hypot(px - hx, py - hy) <= 8
        const target = e.currentTarget
        target.setPointerCapture(e.pointerId)
        const apply = (ev: { clientX: number; clientY: number }) => {
          const [qx, qy] = local(ev)
          if (onHandle) {
            const angle = Math.round((Math.atan2(cy - qy, qx - cx) * 180) / Math.PI)
            const radius = Math.min(2, Math.max(0.02, Math.hypot(qx - cx, qy - cy) / scale))
            onChange({ ...spec, angle, radius: spec.light === 'infinite' ? spec.radius : Math.round(radius * 1000) / 1000 })
          } else {
            onChange({ ...spec, x: Math.round((qx / pw) * 1000) / 1000, y: Math.round((qy / ph) * 1000) / 1000 })
          }
        }
        apply(e)
        const move = (ev: PointerEvent) => apply(ev)
        const up = () => {
          target.removeEventListener('pointermove', move)
          target.removeEventListener('pointerup', up)
        }
        target.addEventListener('pointermove', move)
        target.addEventListener('pointerup', up)
      }}
    >
      <ImageCanvas width={thumb.w} height={thumb.h} data={thumb.data} />
      <svg className="light-overlay" width={pw} height={ph} viewBox={`0 0 ${pw} ${ph}`}>
        {spec.light === 'spot' ? (
          <>
            <ellipse cx={cx} cy={cy} rx={reach} ry={reach * 0.6} transform={`rotate(${-spec.angle} ${cx} ${cy})`} className="light-ring" />
            <ellipse cx={cx} cy={cy} rx={reach * (spec.hotspot / 100)} ry={reach * 0.6 * (spec.hotspot / 100)} transform={`rotate(${-spec.angle} ${cx} ${cy})`} className="light-hot" />
          </>
        ) : spec.light === 'point' ? (
          <circle cx={cx} cy={cy} r={reach} className="light-ring" />
        ) : null}
        {spec.light !== 'point' ? <line x1={cx} y1={cy} x2={hx} y2={hy} className="light-ring" /> : null}
        {spec.light !== 'point' ? <rect x={hx - 3} y={hy - 3} width={6} height={6} className="light-handle" /> : null}
        <circle cx={cx} cy={cy} r={4} className="light-handle" />
      </svg>
    </span>
  )
}

export function LightingEffectsDialog() {
  const s = useSticky()
  const [spec, setSpec] = s<LightingSpec>(DEFAULT_LIGHTING)
  const [preview, setPreview] = s(true)
  const thumb = useCompositeThumb()
  const filter: FilterPreview = { kind: 'lighting_effects', radius: 1, lighting: spec }
  const ok = useWorkerPreview(filter, preview, true, 150)
  useEnter(ok)
  useCancel(close)
  const set = (patch: Partial<LightingSpec>) => setSpec({ ...spec, ...patch })
  const slider = (label: string, key: 'intensity' | 'hotspot' | 'exposure' | 'gloss' | 'metallic' | 'ambience' | 'height', min: number) => (
    <Field label={label}>
      <Slider value={spec[key]} min={min} max={100} format={(v) => `${v}`} onChange={(v) => set({ [key]: v })} width={180} />
    </Field>
  )
  return (
    <FilterDialog title="Lighting Effects" preview={preview} setPreview={setPreview} ok={ok}>
      {thumb ? <LightPad spec={spec} thumb={thumb} onChange={setSpec} /> : null}
      <Field label="Light:">
        <Dropdown<LightingSpec['light']> value={spec.light} options={LIGHTS} width={120} onChange={(light) => set({ light })} />
      </Field>
      <Field label="Color:">
        <ColorField value={spec.color} onChange={(color) => set({ color })} />
      </Field>
      {slider('Intensity:', 'intensity', -100)}
      {spec.light === 'spot' ? slider('Hotspot:', 'hotspot', 0) : null}
      <Field label="Colorize:">
        <ColorField value={spec.colorize} onChange={(colorize) => set({ colorize })} />
      </Field>
      {slider('Exposure:', 'exposure', -100)}
      {slider('Gloss:', 'gloss', -100)}
      {slider('Metallic:', 'metallic', -100)}
      {slider('Ambience:', 'ambience', -100)}
      <Field label="Texture:">
        <Dropdown<LightingSpec['texture']> value={spec.texture} options={TEXTURES} width={120} onChange={(texture) => set({ texture })} />
      </Field>
      {spec.texture !== 'none' ? slider('Height:', 'height', 0) : null}
      <button className="small light-reset" onClick={() => setSpec(DEFAULT_LIGHTING)}>
        Reset
      </button>
    </FilterDialog>
  )
}

const TREES: readonly { id: TreeSpec['tree']; label: string }[] = [
  { id: 'oak', label: 'Oak' },
  { id: 'maple', label: 'Maple (Autumn)' },
  { id: 'birch', label: 'Birch' },
  { id: 'pine', label: 'Pine' },
  { id: 'cherry', label: 'Cherry Blossom' },
  { id: 'bare', label: 'Bare Tree' },
]

const DEFAULT_TREE: TreeSpec = { tree: 'oak', seed: 1, light: 45, leaves: 70, leaf_size: 100, height: 100, thickness: 100 }

export function TreeDialog() {
  const s = useSticky()
  const [spec, setSpec] = s<TreeSpec>(DEFAULT_TREE)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'tree', radius: 1, tree: spec }
  const ok = useWorkerPreview(filter, preview, true, 150)
  useEnter(ok)
  useCancel(close)
  const set = (patch: Partial<TreeSpec>) => setSpec({ ...spec, ...patch })
  const slider = (label: string, key: 'light' | 'leaves' | 'leaf_size' | 'height' | 'thickness', min: number, max: number, unit: string) => (
    <Field label={label}>
      <Slider value={spec[key]} min={min} max={max} format={(v) => `${v}${unit}`} onChange={(v) => set({ [key]: v })} width={180} />
    </Field>
  )
  return (
    <FilterDialog title="Tree" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Base Tree Type:">
        <Dropdown<TreeSpec['tree']> value={spec.tree} options={TREES} width={170} onChange={(tree) => set({ tree })} />
      </Field>
      {slider('Light Direction:', 'light', -180, 180, '°')}
      {spec.tree !== 'bare' ? slider('Leaves Amount:', 'leaves', 0, 100, '') : null}
      {spec.tree !== 'bare' ? slider('Leaves Size:', 'leaf_size', 25, 300, '%') : null}
      {slider('Branches Height:', 'height', 25, 300, '%')}
      {slider('Branches Thickness:', 'thickness', 25, 400, '%')}
      <Field label="Arrangement:">
        <span className="field-static">{spec.seed}</span>
        <button className="small" onClick={() => set({ seed: 1 + Math.floor(Math.random() * 99999) })}>
          Randomize
        </button>
      </Field>
    </FilterDialog>
  )
}

const FRAMES: readonly { id: FrameSpec['style']; label: string }[] = [
  { id: 'vine', label: 'Vine' },
  { id: 'flowers', label: 'Flowers' },
  { id: 'dots', label: 'Dots' },
  { id: 'bevel', label: 'Bevel' },
]

const DEFAULT_FRAME: FrameSpec = { style: 'flowers', seed: 1, margin: 4, size: 100, density: 50, color: [70, 110, 40], accent: [230, 90, 120] }

export function PictureFrameDialog() {
  const s = useSticky()
  const [spec, setSpec] = s<FrameSpec>(DEFAULT_FRAME)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'picture_frame', radius: 1, frame: spec }
  const ok = useWorkerPreview(filter, preview, true, 150)
  useEnter(ok)
  useCancel(close)
  const set = (patch: Partial<FrameSpec>) => setSpec({ ...spec, ...patch })
  return (
    <FilterDialog title="Picture Frame" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Frame:">
        <Dropdown<FrameSpec['style']> value={spec.style} options={FRAMES} width={150} onChange={(style) => set({ style })} />
      </Field>
      <Field label={spec.style === 'bevel' ? 'Frame Color:' : 'Vine Color:'}>
        <ColorField value={spec.color} onChange={(color) => set({ color })} />
      </Field>
      {spec.style === 'flowers' || spec.style === 'dots' ? (
        <Field label={spec.style === 'dots' ? 'Dot Color:' : 'Flower Color:'}>
          <ColorField value={spec.accent} onChange={(accent) => set({ accent })} />
        </Field>
      ) : null}
      <Field label="Margin:">
        <Slider value={spec.margin} min={0} max={25} format={(v) => `${v}%`} onChange={(margin) => set({ margin })} width={180} />
      </Field>
      <Field label="Size:">
        <Slider value={spec.size} min={25} max={300} format={(v) => `${v}%`} onChange={(size) => set({ size })} width={180} />
      </Field>
      {spec.style !== 'bevel' ? (
        <Field label="Density:">
          <Slider value={spec.density} min={0} max={100} format={(v) => `${v}`} onChange={(density) => set({ density })} width={180} />
        </Field>
      ) : null}
      <Field label="Arrangement:">
        <span className="field-static">{spec.seed}</span>
        <button className="small" onClick={() => set({ seed: 1 + Math.floor(Math.random() * 99999) })}>
          Randomize
        </button>
      </Field>
    </FilterDialog>
  )
}

const FLAMES: readonly { id: FlameSpec['style']; label: string }[] = [
  { id: 'along', label: 'One Flame Along Path' },
  { id: 'multiple', label: 'Multiple Flames Along Path' },
  { id: 'directed', label: 'Multiple Flames Path Directed' },
  { id: 'candle', label: 'Candle Light' },
]

const DEFAULT_FLAME: FlameSpec = { style: 'multiple', seed: 1, length: 120, width: 40, interval: 40, turbulence: 50, angle: -90 }

export function FlameDialog() {
  const doc = useDoc()
  const activePath = useApp((st) => st.activePath)
  const path = doc ? pathOf(doc.snapshot.paths, activePath, doc.activeLayerId) : null
  const s = useSticky()
  const [spec, setSpec] = s<FlameSpec>(DEFAULT_FLAME)
  const [custom, setCustom] = s(false)
  const [color, setColor] = s<readonly [number, number, number]>([60, 140, 255])
  const [preview, setPreview] = s(true)
  const flame = { ...spec, ...(custom ? { color } : {}), subpaths: path?.subpaths ?? [] }
  const filter: FilterPreview = { kind: 'flame', radius: 1, flame }
  const ok = useWorkerPreview(filter, preview, !!path?.subpaths.length, 150)
  useEnter(ok)
  useCancel(close)
  const set = (patch: Partial<FlameSpec>) => setSpec({ ...spec, ...patch })
  const slider = (label: string, key: 'length' | 'width' | 'interval' | 'turbulence', min: number, max: number) => (
    <Field label={label}>
      <Slider value={spec[key]} min={min} max={max} format={(v) => `${v}`} onChange={(v) => set({ [key]: v })} width={180} />
    </Field>
  )
  return (
    <FilterDialog title="Flame" preview={preview} setPreview={setPreview} ok={ok}>
      {!path?.subpaths.length ? <p className="dialog-message">Select a path first: Flame draws along the active path.</p> : null}
      <Field label="Flame Type:">
        <Dropdown<FlameSpec['style']> value={spec.style} options={FLAMES} width={230} onChange={(style) => set({ style })} />
      </Field>
      {slider('Length:', 'length', 5, 1000)}
      {slider('Width:', 'width', 2, 400)}
      {spec.style !== 'along' && spec.style !== 'candle' ? slider('Interval:', 'interval', 2, 400) : null}
      {spec.style !== 'directed' ? (
        <Field label="Angle:">
          <Slider value={spec.angle} min={-180} max={180} format={(v) => `${v}°`} onChange={(angle) => set({ angle })} width={180} />
        </Field>
      ) : null}
      {slider('Turbulence:', 'turbulence', 0, 100)}
      <Field label="Color:">
        <Check label="Use Custom Color" checked={custom} onChange={setCustom} />
        {custom ? <ColorField value={color} onChange={(c) => setColor([c[0], c[1], c[2]])} /> : null}
      </Field>
      <Field label="Arrangement:">
        <span className="field-static">{spec.seed}</span>
        <button className="small" onClick={() => set({ seed: 1 + Math.floor(Math.random() * 99999) })}>
          Randomize
        </button>
      </Field>
    </FilterDialog>
  )
}

import { useDoc } from '../../../state/store.ts'
import type { FilterPreview } from '../../../model/types.ts'
import { Check, Dropdown, Field, NumberField, Slider } from '../../widgets/widgets.tsx'
import { close, Radios, useCancel, useEnter } from '../frame.tsx'
import { useFilterPreview, useWorkerPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'

export function WaveDialog() {
  const s = useSticky()
  const [wavelength, setWavelength] = s(40)
  const [amplitude, setAmplitude] = s(10)
  const [type, setType] = s<'sine' | 'triangle' | 'square'>('sine')
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'wave', radius: 1, wavelength, amplitude, waveType: type }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Wave" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Wavelength:">
        <Slider value={wavelength} min={1} max={999} format={(v) => `${v} px`} onChange={setWavelength} width={240} />
      </Field>
      <Field label="Amplitude:">
        <Slider value={amplitude} min={0} max={999} format={(v) => `${v} px`} onChange={setAmplitude} width={240} />
      </Field>
      <span className="muted">Type</span>
      <Check label="Sine" checked={type === 'sine'} onChange={() => setType('sine')} />
      <Check label="Triangle" checked={type === 'triangle'} onChange={() => setType('triangle')} />
      <Check label="Square" checked={type === 'square'} onChange={() => setType('square')} />
    </FilterDialog>
  )
}

const ZIGZAG_STYLES = [
  { id: 'around_center', label: 'Around Center' },
  { id: 'out_from_center', label: 'Out From Center' },
  { id: 'pond_ripples', label: 'Pond Ripples' },
] as const

export function ZigZagDialog() {
  const s = useSticky()
  const [amount, setAmount] = s(10)
  const [ridges, setRidges] = s(5)
  const [style, setStyle] = s<'around_center' | 'out_from_center' | 'pond_ripples'>('pond_ripples')
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'zigzag', radius: 1, amount: amount / 100, ridges, zigStyle: style }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="ZigZag" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={amount} min={-100} max={100} format={(v) => `${v}`} onChange={setAmount} width={240} />
      </Field>
      <Field label="Ridges:">
        <Slider value={ridges} min={0} max={20} format={(v) => `${v}`} onChange={setRidges} width={240} />
      </Field>
      <Field label="Style:">
        <Dropdown<'around_center' | 'out_from_center' | 'pond_ripples'> value={style} options={ZIGZAG_STYLES} width={150} onChange={setStyle} />
      </Field>
    </FilterDialog>
  )
}

export function TwirlDialog() {
  const s = useSticky()
  const [angle, setAngle] = s(50)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'twirl', radius: 1, angle }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Twirl" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Angle:">
        <Slider value={angle} min={-999} max={999} format={(v) => `${v}°`} onChange={setAngle} width={260} />
      </Field>
    </FilterDialog>
  )
}

function AmountDistortDialog({ kind, title, initial }: { kind: 'pinch' | 'spherize'; title: string; initial: number }) {
  const s = useSticky()
  const [amount, setAmount] = s(initial)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind, radius: 1, amount: amount / 100 }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title={title} preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={amount} min={-100} max={100} format={(v) => `${v}%`} onChange={setAmount} width={260} />
      </Field>
    </FilterDialog>
  )
}

export function PinchDialog() {
  return <AmountDistortDialog kind="pinch" title="Pinch" initial={50} />
}

export function SpherizeDialog() {
  return <AmountDistortDialog kind="spherize" title="Spherize" initial={100} />
}

export function PolarDialog() {
  const s = useSticky()
  const [mode, setMode] = s<'rect_to_polar' | 'polar_to_rect'>('rect_to_polar')
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'polar', radius: 1, mode }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Polar Coordinates" preview={preview} setPreview={setPreview} ok={ok}>
      <Check label="Rectangular to Polar" checked={mode === 'rect_to_polar'} onChange={() => setMode('rect_to_polar')} />
      <Check label="Polar to Rectangular" checked={mode === 'polar_to_rect'} onChange={() => setMode('polar_to_rect')} />
    </FilterDialog>
  )
}

const RIPPLE_SIZES: readonly { id: 'small' | 'medium' | 'large'; label: string; wavelength: number }[] = [
  { id: 'small', label: 'Small', wavelength: 8 },
  { id: 'medium', label: 'Medium', wavelength: 16 },
  { id: 'large', label: 'Large', wavelength: 32 },
]

export function RippleDialog() {
  const s = useSticky()
  const [amount, setAmount] = s(100)
  const [size, setSize] = s<'small' | 'medium' | 'large'>('medium')
  const [preview, setPreview] = s(true)
  const wavelength = RIPPLE_SIZES.find((s) => s.id === size)!.wavelength
  const filter: FilterPreview = { kind: 'ripple', radius: 1, amount: amount / 100, wavelength }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Ripple" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={amount} min={-200} max={200} format={(v) => `${v}%`} onChange={setAmount} width={260} />
      </Field>
      <Field label="Size:">
        <Dropdown<'small' | 'medium' | 'large'> value={size} options={RIPPLE_SIZES} width={120} onChange={setSize} />
      </Field>
    </FilterDialog>
  )
}

export function DisplaceDialog() {
  const doc = useDoc()
  const s = useSticky()
  const [horizontal, setHorizontal] = s(10)
  const [vertical, setVertical] = s(10)
  const [map, setMap] = s<'stretch' | 'tile'>('stretch')
  const [undefinedArea, setUndefinedArea] = s<'wrap' | 'repeat'>('repeat')
  const [rawMap, setMapId] = s('')
  const [preview, setPreview] = s(true)
  const target = doc?.activeLayerId
  const layers = (doc?.layers ?? []).filter((n) => n.kind !== 'group' && n.kind !== 'adjustment' && n.id !== target)
  const mapId = layers.some((n) => n.id === rawMap) ? rawMap : (layers[0]?.id ?? '')
  const filter: FilterPreview = { kind: 'displace', radius: 1, displace: { horizontal, vertical, map, undefined: undefinedArea, mapId } }
  const ok = useWorkerPreview(filter, preview, mapId !== '', 250)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Displace" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Horizontal Scale:">
        <NumberField value={horizontal} min={-999} max={999} unit="%" width={64} onChange={setHorizontal} />
      </Field>
      <Field label="Vertical Scale:">
        <NumberField value={vertical} min={-999} max={999} unit="%" width={64} onChange={setVertical} />
      </Field>
      <Field label="Map Layer:">
        {layers.length ? (
          <Dropdown<string> value={mapId} options={layers.map((n) => ({ id: n.id, label: n.name }))} width={200} onChange={setMapId} />
        ) : (
          <span className="muted">Add another pixel layer to use as the map</span>
        )}
      </Field>
      <span className="dialog-section">Displacement Map:</span>
      <Radios
        value={map}
        options={[
          { id: 'stretch', label: 'Stretch to Fit' },
          { id: 'tile', label: 'Tile' },
        ]}
        onChange={setMap}
      />
      <span className="dialog-section">Undefined Areas:</span>
      <Radios
        value={undefinedArea}
        options={[
          { id: 'wrap', label: 'Wrap Around' },
          { id: 'repeat', label: 'Repeat Edge Pixels' },
        ]}
        onChange={setUndefinedArea}
      />
    </FilterDialog>
  )
}

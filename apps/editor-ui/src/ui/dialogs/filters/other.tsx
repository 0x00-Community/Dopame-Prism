import { useState } from 'react'
import { useDoc } from '../../../core/store.ts'
import type { FilterPreview } from '../../../core/types.ts'
import { NumberBox } from '../../adjustControls.tsx'
import { Check, Field, Slider } from '../../widgets.tsx'
import { useEnter } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, RadiusField, FilterDialog } from './shared.tsx'

// Filter > Other > High Pass (protocol §5.11): 128 plus the detail a Gaussian blur removes.
export function HighPassDialog() {
  const [text, setText] = useState('10.0')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'high_pass', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 10) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="High Pass" preview={preview} setPreview={setPreview} ok={ok}>
      <RadiusField text={text} onText={setText} fallback={10} />
    </FilterDialog>
  )
}

// Filter > Other > Minimum / Maximum (protocol §5.11): the darkest / lightest value in a square.
export function ExtremeDialog({ kind }: { kind: 'minimum' | 'maximum' }) {
  const [radius, setRadius] = useState(1)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind, radius }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title={kind === 'minimum' ? 'Minimum' : 'Maximum'} preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={1} max={500} format={(v) => `${v} px`} onChange={setRadius} width={220} />
      </Field>
      <Field label="Preserve:">
        <span className="field-static">Squareness</span>
      </Field>
    </FilterDialog>
  )
}

// Filter > Other > Offset (protocol §5.11): shift the layer; Undefined Areas says what
// fills the uncovered side (Wrap Around makes seamless tiles).
export function OffsetDialog() {
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const [dx, setDx] = useState(Math.round(w / 2))
  const [dy, setDy] = useState(Math.round(h / 2))
  const [undefinedAreas, setUndefined] = useState<'transparent' | 'repeat' | 'wrap'>('wrap')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'offset', radius: 1, offsetX: dx, offsetY: dy, undefinedAreas }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Offset" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Horizontal:">
        <Slider value={dx} min={-w} max={w} format={(v) => `${v} px right`} onChange={setDx} width={240} />
      </Field>
      <Field label="Vertical:">
        <Slider value={dy} min={-h} max={h} format={(v) => `${v} px down`} onChange={setDy} width={240} />
      </Field>
      <span className="muted">Undefined Areas</span>
      <Check label="Set to Transparent" checked={undefinedAreas === 'transparent'} onChange={() => setUndefined('transparent')} />
      <Check label="Repeat Edge Pixels" checked={undefinedAreas === 'repeat'} onChange={() => setUndefined('repeat')} />
      <Check label="Wrap Around" checked={undefinedAreas === 'wrap'} onChange={() => setUndefined('wrap')} />
    </FilterDialog>
  )
}

// Filter > Other > HSB/HSL (protocol §5.11): Input Mode RGB; Row Order HSB or HSL is
// written into the red, green and blue channels.
export function HsbHslDialog() {
  const [mode, setMode] = useState<'hsb' | 'hsl'>('hsb')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'hsb_hsl', radius: 1, hsMode: mode }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="HSB/HSL Parameters" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="muted">Input Mode: RGB</span>
      <span className="muted">Row Order</span>
      <Check label="HSB" checked={mode === 'hsb'} onChange={() => setMode('hsb')} />
      <Check label="HSL" checked={mode === 'hsl'} onChange={() => setMode('hsl')} />
    </FilterDialog>
  )
}

// Filter > Other > Custom (protocol §5.11): a 5x5 convolution with Scale and Offset;
// starts as Photoshop's sharpen example (5 in the centre, -1 around it).
export function CustomFilterDialog() {
  const [cells, setCells] = useState<string[]>(() => Array.from({ length: 25 }, (_, i) => (i === 12 ? '5' : [7, 11, 13, 17].includes(i) ? '-1' : '')))
  const [scale, setScale] = useState('1')
  const [offset, setOffset] = useState('0')
  const [preview, setPreview] = useState(true)
  const num = (s: string, lo: number, hi: number, fallback: number) => {
    const v = Number.parseInt(s, 10)
    return Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : fallback
  }
  const kernel = cells.map((c) => num(c, -999, 999, 0))
  const filter: FilterPreview = { kind: 'custom', radius: 1, kernel, scale: num(scale, 1, 9999, 1), offset: num(offset, -9999, 9999, 0) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Custom" preview={preview} setPreview={setPreview} ok={ok}>
      <div className="custom-kernel" style={{ display: 'grid', gridTemplateColumns: 'repeat(5, 48px)', gap: 4, justifyContent: 'center' }}>
        {cells.map((c, i) => (
          <NumberBox key={i} value={c} width={48} onChange={(v) => setCells((old) => old.map((o, k) => (k === i ? v : o)))} />
        ))}
      </div>
      <Field label="Scale:">
        <NumberBox value={scale} width={64} onChange={setScale} />
      </Field>
      <Field label="Offset:">
        <NumberBox value={offset} width={64} onChange={setOffset} />
      </Field>
    </FilterDialog>
  )
}

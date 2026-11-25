import { useDoc } from '../../../state/store.ts'
import type { FilterPreview } from '../../../model/types.ts'
import { Check, Field, NumberField, Slider } from '../../widgets/widgets.tsx'
import { useEnter } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, RadiusField, FilterDialog } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'

export function HighPassDialog() {
  const s = useSticky()
  const [text, setText] = s('10.0')
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'high_pass', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 10) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="High Pass" preview={preview} setPreview={setPreview} ok={ok}>
      <RadiusField text={text} onText={setText} fallback={10} />
    </FilterDialog>
  )
}

export function ExtremeDialog({ kind }: { kind: 'minimum' | 'maximum' }) {
  const s = useSticky()
  const [radius, setRadius] = s(1)
  const [preview, setPreview] = s(true)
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

export function OffsetDialog() {
  const s = useSticky()
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const [dx, setDx] = s(Math.round(w / 2))
  const [dy, setDy] = s(Math.round(h / 2))
  const [undefinedAreas, setUndefined] = s<'transparent' | 'repeat' | 'wrap'>('wrap')
  const [preview, setPreview] = s(true)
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

export function HsbHslDialog() {
  const s = useSticky()
  const [mode, setMode] = s<'hsb' | 'hsl'>('hsb')
  const [preview, setPreview] = s(true)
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

export function CustomFilterDialog() {
  const s = useSticky()
  const [cells, setCells] = s<string[]>(() => Array.from({ length: 25 }, (_, i) => (i === 12 ? '5' : [7, 11, 13, 17].includes(i) ? '-1' : '')))
  const [scale, setScale] = s('1')
  const [offset, setOffset] = s('0')
  const [preview, setPreview] = s(true)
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
          <NumberField
            key={i}
            className=""
            width={48}
            value={num(c, -999, 999, 0)}
            min={-999}
            max={999}
            emptyValue={0}
            format={(v) => (v === 0 ? '' : String(v))}
            live
            onChange={(v) => setCells((old) => old.map((o, k) => (k === i ? (v === 0 ? '' : String(v)) : o)))}
          />
        ))}
      </div>
      <Field label="Scale:">
        <NumberField className="" width={64} value={num(scale, 1, 9999, 1)} min={1} max={9999} live onChange={(v) => setScale(String(v))} />
      </Field>
      <Field label="Offset:">
        <NumberField className="" width={64} value={num(offset, -9999, 9999, 0)} min={-9999} max={9999} live onChange={(v) => setOffset(String(v))} />
      </Field>
    </FilterDialog>
  )
}

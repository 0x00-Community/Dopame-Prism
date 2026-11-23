import { useState } from 'react'
import { useApp } from '../../../core/store.ts'
import type { FilterPreview } from '../../../core/types.ts'
import { Check, Field, Slider } from '../../widgets.tsx'
import { useEnter } from '../frame.tsx'
import { useFilterPreview, FilterDialog } from './shared.tsx'

// Filter > Stylize > Emboss (protocol §5.11): grey relief lit from Angle.
export function EmbossDialog() {
  const [angle, setAngle] = useState(135)
  const [height, setHeight] = useState(3)
  const [amount, setAmount] = useState(100)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'emboss', radius: 1, angle, height, amount: amount / 100 }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Emboss" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Angle:">
        <Slider value={angle} min={-180} max={180} format={(v) => `${v}°`} onChange={setAngle} width={220} />
      </Field>
      <Field label="Height:">
        <Slider value={height} min={1} max={10} format={(v) => `${v} px`} onChange={setHeight} width={220} />
      </Field>
      <Field label="Amount:">
        <Slider value={amount} min={1} max={500} format={(v) => `${v}%`} onChange={setAmount} width={220} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Stylize > Tiles (protocol §5.11): square tiles shifted at random; the gaps
// show the background colour.
export function TilesDialog() {
  const [count, setCount] = useState(10)
  const [maxOffset, setMaxOffset] = useState(10)
  const [preview, setPreview] = useState(true)
  const background = useApp((s) => s.bg)
  const filter: FilterPreview = { kind: 'tiles', radius: 1, tileCount: count, maxOffset, background }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Tiles" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Number of Tiles:">
        <Slider value={count} min={1} max={99} format={(v) => `${v}`} onChange={setCount} width={220} />
      </Field>
      <Field label="Maximum Offset:">
        <Slider value={maxOffset} min={1} max={99} format={(v) => `${v}%`} onChange={setMaxOffset} width={220} />
      </Field>
      <span className="muted">Fill Empty Area With: Background Color</span>
    </FilterDialog>
  )
}

// Filter > Stylize > Trace Contour (protocol §5.11): thin lines where each channel
// crosses Level, on the Lower or Upper side.
export function TraceContourDialog() {
  const [level, setLevel] = useState(128)
  const [edge, setEdge] = useState<'lower' | 'upper'>('lower')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'trace_contour', radius: 1, threshold: level, edge }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Trace Contour" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Level:">
        <Slider value={level} min={0} max={255} format={(v) => `${v}`} onChange={setLevel} width={240} />
      </Field>
      <span className="muted">Edge</span>
      <Check label="Lower" checked={edge === 'lower'} onChange={() => setEdge('lower')} />
      <Check label="Upper" checked={edge === 'upper'} onChange={() => setEdge('upper')} />
    </FilterDialog>
  )
}

// Filter > Stylize > Wind (protocol §5.11): bright pixels streak downwind.
export function WindDialog() {
  const [method, setMethod] = useState<'wind' | 'blast'>('wind')
  const [from, setFrom] = useState<'left' | 'right'>('right')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'wind', radius: 1, windMethod: method, windFrom: from }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Wind" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="muted">Method</span>
      <Check label="Wind" checked={method === 'wind'} onChange={() => setMethod('wind')} />
      <Check label="Blast" checked={method === 'blast'} onChange={() => setMethod('blast')} />
      <span className="muted">Direction</span>
      <Check label="From the Right" checked={from === 'right'} onChange={() => setFrom('right')} />
      <Check label="From the Left" checked={from === 'left'} onChange={() => setFrom('left')} />
    </FilterDialog>
  )
}

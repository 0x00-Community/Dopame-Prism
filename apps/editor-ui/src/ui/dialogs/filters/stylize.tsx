import { useApp } from '../../../state/store.ts'
import type { FilterPreview } from '../../../model/types.ts'
import { Check, Field, NumberField, Slider } from '../../widgets/widgets.tsx'
import { close, Radios, useCancel, useEnter } from '../frame.tsx'
import { useFilterPreview, useWorkerPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'

export function EmbossDialog() {
  const s = useSticky()
  const [angle, setAngle] = s(135)
  const [height, setHeight] = s(3)
  const [amount, setAmount] = s(100)
  const [preview, setPreview] = s(true)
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

export function TilesDialog() {
  const s = useSticky()
  const [count, setCount] = s(10)
  const [maxOffset, setMaxOffset] = s(10)
  const [preview, setPreview] = s(true)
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

export function TraceContourDialog() {
  const s = useSticky()
  const [level, setLevel] = s(128)
  const [edge, setEdge] = s<'lower' | 'upper'>('lower')
  const [preview, setPreview] = s(true)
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

export function WindDialog() {
  const s = useSticky()
  const [method, setMethod] = s<'wind' | 'blast'>('wind')
  const [from, setFrom] = s<'left' | 'right'>('right')
  const [preview, setPreview] = s(true)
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

export function ExtrudeDialog() {
  const s = useSticky()
  const [type, setType] = s<'blocks' | 'pyramids'>('blocks')
  const [size, setSize] = s(30)
  const [depth, setDepth] = s(30)
  const [depthMode, setDepthMode] = s<'random' | 'level'>('random')
  const [solid, setSolid] = s(false)
  const [maskIncomplete, setMaskIncomplete] = s(false)
  const [seed] = s(() => Math.floor(Math.random() * 2 ** 31))
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'extrude', radius: 1, seed, extrude: { type, size, depth, depthMode, solid, maskIncomplete } }
  const ok = useWorkerPreview(filter, preview, true, 250)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Extrude" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="dialog-section">Type:</span>
      <Radios
        value={type}
        options={[
          { id: 'blocks', label: 'Blocks' },
          { id: 'pyramids', label: 'Pyramids' },
        ]}
        onChange={setType}
      />
      <Field label="Size:">
        <NumberField value={size} min={2} max={255} unit="pixels" width={88} onChange={setSize} />
      </Field>
      <Field label="Depth:">
        <NumberField value={depth} min={1} max={255} width={56} onChange={setDepth} />
      </Field>
      <Radios
        value={depthMode}
        options={[
          { id: 'random', label: 'Random' },
          { id: 'level', label: 'Level-based' },
        ]}
        onChange={setDepthMode}
      />
      <Check label="Solid Front Faces" checked={solid} disabled={type === 'pyramids'} onChange={setSolid} />
      <Check label="Mask Incomplete Blocks" checked={maskIncomplete} onChange={setMaskIncomplete} />
    </FilterDialog>
  )
}

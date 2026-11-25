import { useApp } from '../../../state/store.ts'
import type { FilterPreview, MezzotintType } from '../../../model/types.ts'
import { Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { close, useCancel, useEnter } from '../frame.tsx'
import { useFilterPreview, useWorkerPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'

export function MosaicDialog() {
  const s = useSticky()
  const [cell, setCell] = s(8)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'mosaic', radius: 1, cell }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Mosaic" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Cell Size:">
        <Slider value={cell} min={2} max={200} format={(v) => `${v} square`} onChange={setCell} width={240} />
      </Field>
    </FilterDialog>
  )
}

function CellFilterDialog({ kind, title, initial }: { kind: 'crystallize' | 'pointillize'; title: string; initial: number }) {
  const s = useSticky()
  const [cell, setCell] = s(initial)
  const [preview, setPreview] = s(true)
  const background = useApp((s) => s.bg)
  const filter: FilterPreview = { kind, radius: 1, cell, ...(kind === 'pointillize' ? { background } : {}) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title={title} preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Cell Size:">
        <Slider value={cell} min={3} max={300} format={(v) => `${v}`} onChange={setCell} width={240} />
      </Field>
    </FilterDialog>
  )
}

export function CrystallizeDialog() {
  return <CellFilterDialog kind="crystallize" title="Crystallize" initial={10} />
}

export function PointillizeDialog() {
  return <CellFilterDialog kind="pointillize" title="Pointillize" initial={8} />
}

const MEZZOTINT_TYPES: readonly { id: MezzotintType; label: string }[] = [
  { id: 'fine_dots', label: 'Fine Dots' },
  { id: 'medium_dots', label: 'Medium Dots' },
  { id: 'grainy_dots', label: 'Grainy Dots' },
  { id: 'coarse_dots', label: 'Coarse Dots' },
  { id: 'short_lines', label: 'Short Lines' },
  { id: 'medium_lines', label: 'Medium Lines' },
  { id: 'long_lines', label: 'Long Lines' },
  { id: 'short_strokes', label: 'Short Strokes' },
  { id: 'medium_strokes', label: 'Medium Strokes' },
  { id: 'long_strokes', label: 'Long Strokes' },
]

export function MezzotintDialog() {
  const s = useSticky()
  const [type, setType] = s<MezzotintType>('fine_dots')
  const [preview, setPreview] = s(true)
  const [seed] = s(() => Math.floor(Math.random() * 2 ** 31))
  const filter: FilterPreview = { kind: 'mezzotint', radius: 1, mezzotint: type, seed }
  const ok = useWorkerPreview(filter, preview, true, 150)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Mezzotint" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Type:">
        <Dropdown<MezzotintType> value={type} options={MEZZOTINT_TYPES} width={180} onChange={setType} />
      </Field>
    </FilterDialog>
  )
}

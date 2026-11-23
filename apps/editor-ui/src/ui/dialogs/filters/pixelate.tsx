import { useApp } from '../../../core/store.ts'
import type { FilterPreview } from '../../../core/types.ts'
import { Field, Slider } from '../../widgets.tsx'
import { useEnter } from '../frame.tsx'
import { useFilterPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../../core/sticky.ts'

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

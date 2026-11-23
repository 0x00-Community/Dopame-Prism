import { useApp } from '../../../core/store.ts'
import type { FilterPreview } from '../../../core/types.ts'
import { Field, Slider } from '../../widgets.tsx'
import { useEnter } from '../frame.tsx'
import { useFilterPreview, FilterDialog } from './shared.tsx'
import { useSticky } from '../../../core/sticky.ts'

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

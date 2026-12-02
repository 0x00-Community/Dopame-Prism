import { store, useApp } from '../../../state/store.ts'
import { Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function MeasureScaleDialog() {
  const scale = useApp((s) => s.measureScale)
  const keep = useDialogValues()
  const [pixels, setPixels] = keep(scale.pixels)
  const [length, setLength] = keep(scale.length)
  const [units, setUnits] = keep(scale.units)
  const ok = () => {
    store.set({ measureScale: { pixels: Math.max(1, pixels), length: Math.max(0.0001, length), units: units.trim() || 'pixels' }, dialog: null })
  }
  return (
    <DialogFrame title="Measurement Scale" body="dialog-body column adjust" buttons={{ ok }}>
      <Field label="Pixel Length:">
        <NumberField value={pixels} min={1} max={100000} width={72} onChange={setPixels} />
      </Field>
      <Field label="Logical Length:">
        <NumberField value={length} min={0.0001} max={100000} step={0.01} width={72} onChange={setLength} />
      </Field>
      <Field label="Logical Units:">
        <input aria-label="Logical Units" value={units} onChange={(e) => setUnits(e.target.value)} />
      </Field>
    </DialogFrame>
  )
}

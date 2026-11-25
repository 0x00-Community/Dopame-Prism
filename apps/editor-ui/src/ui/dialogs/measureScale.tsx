import { useState } from 'react'
import { store, useApp } from '../../state/store.ts'
import { Field, NumberField } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function MeasureScaleDialog() {
  const scale = useApp((s) => s.measureScale)
  const [pixels, setPixels] = useState(scale.pixels)
  const [length, setLength] = useState(scale.length)
  const [units, setUnits] = useState(scale.units)
  const ok = () => {
    store.set({ measureScale: { pixels: Math.max(1, pixels), length: Math.max(0.0001, length), units: units.trim() || 'pixels' }, dialog: null })
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Measurement Scale</div>
        <div className="dialog-body column adjust">
          <Field label="Pixel Length:">
            <NumberField value={pixels} min={1} max={100000} width={72} onChange={setPixels} />
          </Field>
          <Field label="Logical Length:">
            <NumberField value={length} min={0.0001} max={100000} step={0.01} width={72} onChange={setLength} />
          </Field>
          <Field label="Logical Units:">
            <input aria-label="Logical Units" value={units} onChange={(e) => setUnits(e.target.value)} />
          </Field>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

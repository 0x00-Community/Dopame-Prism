import { useState } from 'react'
import type { FilterPreview } from '../../../core/types.ts'
import { Check, Field, Slider } from '../../widgets.tsx'
import { useEnter, close } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, RadiusField } from './shared.tsx'

export function UnsharpMaskDialog() {
  const [amount, setAmount] = useState(100)
  const [text, setText] = useState('1.0')
  const [threshold, setThreshold] = useState(0)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'unsharp_mask', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 1), amount: amount / 100, threshold }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Unsharp Mask</div>
        <div className="dialog-body column adjust">
          <Field label="Amount:">
            <Slider value={amount} min={1} max={500} format={(v) => `${v}%`} onChange={setAmount} width={220} />
          </Field>
          <RadiusField text={text} onText={setText} fallback={1} />
          <Field label="Threshold:">
            <Slider value={threshold} min={0} max={255} format={(v) => `${v} levels`} onChange={setThreshold} width={220} />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { Field, NumberField } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function ScaleEffectsDialog() {
  const [scale, setScale] = useState(100)
  const ok = () => {
    close()
    actions.scaleEffects(scale)
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Scale Layer Effects</div>
        <div className="dialog-body column adjust">
          <Field label="Scale:">
            <NumberField value={scale} min={1} max={1000} unit="%" width={64} onChange={setScale} />
          </Field>
          <span className="muted">Scales sizes, distances, softening and pattern / gradient scale of the selected layers’ effects.</span>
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

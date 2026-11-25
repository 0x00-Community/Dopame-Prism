import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useDoc } from '../../state/store.ts'
import { Field, NumberField } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function GlobalLightDialog() {
  const doc = useDoc()
  const light = doc?.snapshot.global_light ?? { angle: 120, altitude: 30 }
  const [angle, setAngle] = useState(light.angle)
  const [altitude, setAltitude] = useState(light.altitude)
  const ok = () => {
    close()
    if (angle !== light.angle || altitude !== light.altitude) actions.setGlobalLight(angle, altitude)
  }
  useEnter(ok)
  useCancel(close)
  const rad = (angle * Math.PI) / 180
  const r = 26 * Math.cos((altitude * Math.PI) / 180)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Global Light</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Light</span>
          <Field label="Angle:">
            <span className="global-light-row">
              <svg width="64" height="64" viewBox="-32 -32 64 64" className="global-light-dial" aria-hidden="true">
                <circle r="28" />
                <line x1="0" y1="0" x2={r * Math.cos(rad)} y2={-r * Math.sin(rad)} />
                <circle r="3" cx={r * Math.cos(rad)} cy={-r * Math.sin(rad)} className="global-light-dot" />
              </svg>
              <NumberField value={angle} min={-180} max={360} unit="°" width={56} onChange={setAngle} />
            </span>
          </Field>
          <Field label="Altitude:">
            <NumberField value={altitude} min={0} max={90} unit="°" width={56} onChange={setAltitude} />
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

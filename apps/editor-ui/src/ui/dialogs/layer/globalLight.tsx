import * as actions from '../../../actions/index.ts'
import { useDoc } from '../../../state/store.ts'
import { Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function GlobalLightDialog() {
  const doc = useDoc()
  const light = doc?.snapshot.global_light ?? { angle: 120, altitude: 30 }
  const keep = useDialogValues()
  const [angle, setAngle] = keep(light.angle)
  const [altitude, setAltitude] = keep(light.altitude)
  const ok = () => {
    close()
    if (angle !== light.angle || altitude !== light.altitude) actions.setGlobalLight(angle, altitude)
  }
  const rad = (angle * Math.PI) / 180
  const r = 26 * Math.cos((altitude * Math.PI) / 180)
  return (
    <DialogFrame title="Global Light" body="dialog-body column adjust" buttons={{ ok }}>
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
    </DialogFrame>
  )
}

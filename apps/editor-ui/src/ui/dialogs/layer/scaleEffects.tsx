import * as actions from '../../../actions/index.ts'
import { Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function ScaleEffectsDialog() {
  const keep = useDialogValues()
  const [scale, setScale] = keep(100)
  const ok = () => {
    close()
    actions.scaleEffects(scale)
  }
  return (
    <DialogFrame title="Scale Layer Effects" body="dialog-body column adjust" buttons={{ ok }}>
      <Field label="Scale:">
        <NumberField value={scale} min={1} max={1000} unit="%" width={64} onChange={setScale} />
      </Field>
      <span className="muted">Scales sizes, distances, softening and pattern / gradient scale of the selected layers’ effects.</span>
    </DialogFrame>
  )
}

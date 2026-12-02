import * as actions from '../../../actions/index.ts'
import { useSticky } from '../../hooks/sticky.ts'
import { Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'

export function DefringeDialog() {
  const s = useSticky()
  const [width, setWidth] = s(1)
  const ok = () => {
    actions.matting('defringe', width)
    close()
  }
  return (
    <DialogFrame title="Defringe" buttons={{ ok }}>
      <Field label="Width:">
        <NumberField value={width} min={1} max={200} unit="Pixels" onChange={setWidth} />
      </Field>
    </DialogFrame>
  )
}

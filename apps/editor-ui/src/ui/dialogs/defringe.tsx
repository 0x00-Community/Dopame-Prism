import * as actions from '../../actions/index.ts'
import { useSticky } from '../hooks/sticky.ts'
import { Field, NumberField } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function DefringeDialog() {
  const s = useSticky()
  const [width, setWidth] = s(1)
  const ok = () => {
    actions.matting('defringe', width)
    close()
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Defringe</div>
        <div className="dialog-body column">
          <Field label="Width:">
            <NumberField value={width} min={1} max={200} unit="Pixels" onChange={setWidth} />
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

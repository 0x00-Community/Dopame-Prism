import * as actions from '../../actions/index.ts'
import { store } from '../../state/store.ts'
import { useCancel, useEnter } from './frame.tsx'

export function MaskRemoveDialog() {
  const id = store.doc?.activeLayerId
  const close = () => store.set({ dialog: null })
  const apply = () => {
    close()
    if (id) actions.applyMask(id)
  }
  const remove = () => {
    close()
    if (id) actions.deleteMask(id)
  }
  useEnter(apply)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Layer Mask</div>
        <div className="dialog-body column">
          <span>Apply mask to layer before removing?</span>
        </div>
        <div className="dialog-actions">
          <button className="primary" onClick={apply}>
            Apply
          </button>
          <button onClick={close}>Cancel</button>
          <button onClick={remove}>Delete</button>
        </div>
      </div>
    </div>
  )
}

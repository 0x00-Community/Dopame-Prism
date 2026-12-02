import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { DialogFrame } from '../frame.tsx'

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
  return (
    <DialogFrame title="Layer Mask" buttons={{ ok: { label: 'Apply', run: apply }, more: [{ label: 'Delete', run: remove }] }}>
      <span>Apply mask to layer before removing?</span>
    </DialogFrame>
  )
}

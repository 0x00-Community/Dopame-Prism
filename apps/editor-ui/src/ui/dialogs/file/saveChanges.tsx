import * as actions from '../../../actions/index.ts'
import { useDoc } from '../../../state/store.ts'
import { DialogFrame } from '../frame.tsx'

export function SaveChangesDialog() {
  const doc = useDoc()
  return (
    <DialogFrame title="Dopame Prism" label="Save changes" alert body="dialog-body" buttons={{ ok: { label: 'Save', run: () => actions.answerSaveChanges('save') }, cancel: () => actions.answerSaveChanges('cancel'), more: [{ label: 'Don’t Save', run: () => actions.answerSaveChanges('discard') }] }}>
      <p className="save-changes-text">Save changes to the document “{doc?.snapshot.name ?? ''}” before closing?</p>
      <p className="muted">{doc?.binding.smartLink ? 'Saving updates the smart object it was opened from.' : 'If you don’t save, your changes will be lost.'}</p>
    </DialogFrame>
  )
}

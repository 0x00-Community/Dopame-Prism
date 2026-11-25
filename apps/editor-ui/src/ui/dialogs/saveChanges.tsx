import * as actions from '../../actions/index.ts'
import { useDoc } from '../../state/store.ts'
import { useCancel, useEnter } from './frame.tsx'

export function SaveChangesDialog() {
  const doc = useDoc()
  useEnter(() => actions.answerSaveChanges('save'))
  useCancel(() => actions.answerSaveChanges('cancel'))
  return (
    <div className="dialog-backdrop">
      <div className="dialog alert" role="alertdialog" aria-label="Save changes">
        <div className="dialog-title">Dopame PS</div>
        <div className="dialog-body">
          <p className="save-changes-text">Save changes to the document “{doc?.snapshot.name ?? ''}” before closing?</p>
          <p className="muted">{doc?.smartLink ? 'Saving updates the smart object it was opened from.' : 'If you don’t save, your changes will be lost.'}</p>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={() => actions.answerSaveChanges('discard')}>Don’t Save</button>
          <span className="grow" />
          <button onPointerUp={() => actions.answerSaveChanges('cancel')}>Cancel</button>
          <button className="primary" onPointerUp={() => actions.answerSaveChanges('save')}>
            Save
          </button>
        </div>
      </div>
    </div>
  )
}

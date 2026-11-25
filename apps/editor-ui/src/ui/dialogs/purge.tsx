import * as actions from '../../actions/index.ts'
import { store, useApp } from '../../state/store.ts'
import { close, useCancel, useEnter } from './frame.tsx'

const WHAT = { clipboard: 'the clipboard', histories: 'the history of every open document', all: 'the clipboard and the history of every open document' } as const

export function PurgeDialog() {
  const kind = useApp((s) => s.purgeKind)
  const ok = () => {
    store.set({ dialog: null })
    actions.purge(kind)
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog alert" role="alertdialog" aria-label="Purge">
        <div className="dialog-title">Dopame PS</div>
        <div className="dialog-body">
          <p>This will purge {WHAT[kind]}.</p>
          <p className="muted">This cannot be undone. Continue?</p>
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

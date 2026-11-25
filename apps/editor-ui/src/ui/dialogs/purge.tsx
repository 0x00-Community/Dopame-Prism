import * as actions from '../../actions/index.ts'
import { store, useApp } from '../../state/store.ts'
import { DialogFrame } from './frame.tsx'

const WHAT = { clipboard: 'the clipboard', histories: 'the history of every open document', all: 'the clipboard and the history of every open document' } as const

export function PurgeDialog() {
  const kind = useApp((s) => s.purgeKind)
  const ok = () => {
    store.set({ dialog: null })
    actions.purge(kind)
  }
  return (
    <DialogFrame title="Dopame PS" label="Purge" alert body="dialog-body" buttons={{ ok }}>
      <p>This will purge {WHAT[kind]}.</p>
      <p className="muted">This cannot be undone. Continue?</p>
    </DialogFrame>
  )
}

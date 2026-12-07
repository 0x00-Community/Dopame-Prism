import { useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { fileSize, keptReason, keptTotal } from '../../../model/journalHealth.ts'
import { Check } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'

export function RecoveryFilesDialog() {
  const files = useApp((s) => s.keptFiles)
  const back = useApp((s) => s.keptFromRecover)
  const [skipped, setSkipped] = useState<ReadonlySet<string>>(new Set())
  const [confirming, setConfirming] = useState(false)
  const chosen = files.filter((f) => !skipped.has(f.name))
  const bytes = keptTotal(chosen)
  const close = () => {
    store.set(back ? { dialog: 'recover', keptFromRecover: false } : { dialog: null, keptFiles: [], keptFromRecover: false })
  }
  const toggle = (name: string, on: boolean) => {
    const next = new Set(skipped)
    if (on) next.delete(name)
    else next.add(name)
    setSkipped(next)
  }
  if (confirming) {
    const remove = () => {
      const names = chosen.map((f) => f.name)
      setConfirming(false)
      setSkipped(new Set())
      void actions.cleanUpRecoveryFiles(names).then(() => {
        if (store.state.keptFiles.length === 0) close()
      })
    }
    return (
      <DialogFrame title="Dopame Prism" label="Recovery Files" alert body="dialog-body" buttons={{ ok: { label: 'Delete', run: remove }, cancel: { label: 'Back', run: () => setConfirming(false) } }}>
        <p>
          Delete {chosen.length} recovery {chosen.length === 1 ? 'file' : 'files'} ({fileSize(bytes)})?
        </p>
        <p className="muted">Edits that only these files hold cannot be recovered afterwards. This cannot be undone.</p>
      </DialogFrame>
    )
  }
  return (
    <DialogFrame
      title="Recovery Files"
      body="dialog-body column"
      buttons={{ ok: { label: 'Delete…', run: () => setConfirming(true), disabled: chosen.length === 0 }, cancel: { label: back ? 'Back' : 'Close', run: close } }}
    >
      {files.length === 0 ? (
        <span>No recovery files are kept. Every recovery file belongs to an open or listed document.</span>
      ) : (
        <>
          <span>These recovery files were kept because no open or listed document uses them. Choose the ones to delete.</span>
          <ul className="compat-list recovery-files">
            {files.map((f) => (
              <li key={f.name}>
                <Check label={`${f.name} · ${fileSize(f.bytes)} · ${keptReason(f)}`} checked={!skipped.has(f.name)} onChange={(on) => toggle(f.name, on)} />
              </li>
            ))}
          </ul>
          <span className="muted">
            {chosen.length} of {files.length} chosen · {fileSize(bytes)}
          </span>
        </>
      )}
    </DialogFrame>
  )
}

import { useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import type { KeptFile } from '../../../model/wire/snapshot.ts'
import { fileSize, keptReason, keptTotal } from '../../../model/journalHealth.ts'
import { Check } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'

export function RecoveryFilesDialog() {
  const files = useApp((s) => s.keptFiles)
  const back = useApp((s) => s.keptFromRecover)
  // Older-format files may still be a document that could not be taken over yet, so they start unchosen.
  const [skipped, setSkipped] = useState<ReadonlySet<string>>(() => new Set(files.filter((f) => f.reason === 'older format').map((f) => f.name)))
  // The confirm step deletes exactly the files it shows, even if the list refreshes underneath it.
  const [confirming, setConfirming] = useState<readonly KeptFile[] | null>(null)
  const [busy, setBusy] = useState(false)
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
      if (busy) return
      setBusy(true)
      void actions.cleanUpRecoveryFiles(confirming.map((f) => f.name)).then(() => {
        setBusy(false)
        setConfirming(null)
        setSkipped(new Set())
        if (store.state.keptFiles.length === 0) close()
      })
    }
    return (
      <DialogFrame
        title="Dopame Prism"
        label="Recovery Files"
        alert
        destructive
        body="dialog-body"
        buttons={{ ok: { label: 'Delete', run: remove, disabled: busy }, cancel: { label: 'Back', run: () => !busy && setConfirming(null) } }}
      >
        <p>
          Delete {confirming.length} recovery {confirming.length === 1 ? 'file' : 'files'} ({fileSize(keptTotal(confirming))})?
        </p>
        <p className="muted">Edits that only these files hold cannot be recovered afterwards. This cannot be undone.</p>
      </DialogFrame>
    )
  }
  return (
    <DialogFrame
      title="Recovery Files"
      body="dialog-body column"
      buttons={{ ok: { label: 'Delete…', run: () => setConfirming(chosen), disabled: chosen.length === 0 }, cancel: { label: back ? 'Back' : 'Close', run: close } }}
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

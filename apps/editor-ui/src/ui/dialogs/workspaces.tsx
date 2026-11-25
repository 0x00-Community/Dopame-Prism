import { useState } from 'react'
import { BUILTIN_WORKSPACES, deleteWorkspace, saveWorkspace, userWorkspaces } from '../../state/presets/workspaces.ts'
import { Dropdown, Field } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function NewWorkspaceDialog() {
  const [name, setName] = useState('')
  const clean = name.trim()
  const reserved = BUILTIN_WORKSPACES.some((w) => w.name === clean)
  const ok = () => {
    if (!clean || reserved) return
    saveWorkspace(clean)
    close()
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">New Workspace</div>
        <div className="dialog-body column adjust">
          <Field label="Name:">
            <input aria-label="Name" autoFocus value={name} onChange={(e) => setName(e.target.value)} />
          </Field>
          <span className="muted">{reserved ? 'That name belongs to a built-in workspace.' : 'Saves which panels are open and which tab each shows.'}</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!clean || reserved} onPointerUp={ok}>
            Save
          </button>
        </div>
      </div>
    </div>
  )
}

export function DeleteWorkspaceDialog() {
  const names = userWorkspaces().map((w) => w.name)
  const [name, setName] = useState(names[0] ?? '')
  const ok = () => {
    if (name) deleteWorkspace(name)
    close()
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Delete Workspace</div>
        <div className="dialog-body column adjust">
          <Field label="Workspace:">
            <Dropdown<string> value={name} options={names.map((n) => ({ id: n, label: n }))} width={200} onChange={setName} />
          </Field>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!name} onPointerUp={ok}>
            Delete
          </button>
        </div>
      </div>
    </div>
  )
}

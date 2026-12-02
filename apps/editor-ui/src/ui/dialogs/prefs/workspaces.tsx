import { BUILTIN_WORKSPACES, deleteWorkspace, saveWorkspace, userWorkspaces } from '../../../state/presets/workspaces.ts'
import { Dropdown, Field } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function NewWorkspaceDialog() {
  const keep = useDialogValues()
  const [name, setName] = keep('')
  const clean = name.trim()
  const reserved = BUILTIN_WORKSPACES.some((w) => w.name === clean)
  const ok = () => {
    if (!clean || reserved) return
    saveWorkspace(clean)
    close()
  }
  return (
    <DialogFrame title="New Workspace" body="dialog-body column adjust" buttons={{ ok: { label: 'Save', run: ok, disabled: !clean || reserved } }}>
      <Field label="Name:">
        <input aria-label="Name" autoFocus value={name} onChange={(e) => setName(e.target.value)} />
      </Field>
      <span className="muted">{reserved ? 'That name belongs to a built-in workspace.' : 'Saves which panels are open and which tab each shows.'}</span>
    </DialogFrame>
  )
}

export function DeleteWorkspaceDialog() {
  const names = userWorkspaces().map((w) => w.name)
  const keep = useDialogValues()
  const [name, setName] = keep(names[0] ?? '')
  const ok = () => {
    if (name) deleteWorkspace(name)
    close()
  }
  return (
    <DialogFrame title="Delete Workspace" body="dialog-body column adjust" buttons={{ ok: { label: 'Delete', run: ok, disabled: !name } }}>
      <Field label="Workspace:">
        <Dropdown<string> value={name} options={names.map((n) => ({ id: n, label: n }))} width={200} onChange={setName} />
      </Field>
    </DialogFrame>
  )
}

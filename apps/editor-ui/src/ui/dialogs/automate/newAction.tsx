import { macros } from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { Dropdown, Field, fieldKeys } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function NewActionDialog() {
  const sets = useApp((s) => s.macros)
  const selection = useApp((s) => s.macroSelection)
  const keep = useDialogValues()
  const [name, setName] = keep(() => `Action ${sets.reduce((n, s) => n + s.macros.length, 0) + 1}`)
  const [setId, setSetId] = keep(() => selection?.set ?? sets[0]?.id ?? '')
  const close = () => store.set({ dialog: null })
  const record = () => {
    if (!name.trim()) return
    close()
    if (setId) store.set({ macroSelection: { set: setId } })
    macros.newMacro(name.trim())
  }
  return (
    <DialogFrame title="New Action" buttons={{ ok: { label: 'Record', run: record, disabled: !name.trim() } }}>
      <div className="dialog-form">
        <Field label="Name:">
          <input value={name} autoFocus onChange={(e) => setName(e.target.value)} onKeyDown={fieldKeys} />
        </Field>
        {sets.length > 0 ? (
          <Field label="Set:">
            <Dropdown value={setId} options={sets.map((s) => ({ id: s.id, label: s.name }))} width={180} onChange={setSetId} />
          </Field>
        ) : null}
      </div>
    </DialogFrame>
  )
}

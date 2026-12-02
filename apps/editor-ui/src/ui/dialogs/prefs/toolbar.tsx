import { store } from '../../../state/store.ts'
import { DEFAULT_EXTRAS, saveExtras } from '../../../platform/toolbarPrefs.ts'
import { GROUPS, type ToolGroup } from '../../app/toolDefs.ts'
import { Check, Icon } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function EditToolbarDialog() {
  const keep = useDialogValues()
  const [extras, setExtras] = keep<readonly string[]>(store.state.toolbarExtras)
  const groups = GROUPS.filter((g) => g !== 'separator') as ToolGroup[]
  const toggle = (key: string, shown: boolean) => setExtras(shown ? extras.filter((k) => k !== key) : [...extras, key])
  const ok = () => {
    saveExtras(extras)
    store.set({ toolbarExtras: extras, dialog: null })
  }
  return (
    <DialogFrame title="Edit Toolbar" buttons={{ ok: { label: 'Done', run: ok }, more: [{ label: 'Restore Defaults', run: () => setExtras(DEFAULT_EXTRAS) }] }}>
      <span className="muted">Unchecked tools move to Extra Tools (…) at the bottom of the toolbar. Their shortcuts keep working.</span>
      <div className="toolbar-editor">
        {groups.map((g) => (
          <div key={g.key} className="toolbar-editor-row">
            <Check label="" checked={!extras.includes(g.key)} onChange={(shown) => toggle(g.key, shown)} />
            <Icon name={g.tools[0]!.icon} size={15} />
            <span>{g.tools[0]!.label}</span>
            <span className="muted">{g.tools.length > 1 ? `+ ${g.tools.slice(1).map((t) => t.label.replace(/ Tool$/, '')).join(', ')}` : ''}</span>
          </div>
        ))}
      </div>
    </DialogFrame>
  )
}

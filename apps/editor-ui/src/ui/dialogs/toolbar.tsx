import { useState } from 'react'
import { store } from '../../state/store.ts'
import { DEFAULT_EXTRAS, saveExtras } from '../../platform/toolbarPrefs.ts'
import { GROUPS, type ToolGroup } from '../app/toolDefs.ts'
import { Check, Icon } from '../widgets/widgets.tsx'
import { close, useEnter } from './frame.tsx'

export function EditToolbarDialog() {
  const [extras, setExtras] = useState<readonly string[]>(store.state.toolbarExtras)
  const groups = GROUPS.filter((g) => g !== 'separator') as ToolGroup[]
  const toggle = (key: string, shown: boolean) => setExtras(shown ? extras.filter((k) => k !== key) : [...extras, key])
  const ok = () => {
    saveExtras(extras)
    store.set({ toolbarExtras: extras, dialog: null })
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Edit Toolbar</div>
        <div className="dialog-body column">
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
        </div>
        <div className="dialog-actions">
          <button onPointerUp={ok} className="primary">
            Done
          </button>
          <button onPointerUp={close}>Cancel</button>
          <button onPointerUp={() => setExtras(DEFAULT_EXTRAS)}>Restore Defaults</button>
        </div>
      </div>
    </div>
  )
}

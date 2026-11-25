import { useMemo, useState } from 'react'
import { store, useApp } from '../../state/store.ts'
import { commands, type Command } from '../app/menus.ts'
import { formatCombo, parseKeys, saveShortcutOverrides } from '../app/shortcuts.ts'
import { Dropdown } from '../widgets/widgets.tsx'
import { close, useCancel } from './frame.tsx'

const MODIFIERS = new Set(['Meta', 'Control', 'Alt', 'Shift'])

export function KeyboardShortcutsDialog() {
  const saved = useApp((s) => s.shortcuts)
  const [draft, setDraft] = useState<Record<string, string>>({ ...saved })
  const [menu, setMenu] = useState('File')
  const [editing, setEditing] = useState<string | null>(null)
  const [note, setNote] = useState('')
  const all = useMemo(() => commands(), [])
  const keysOf = (c: Command) => (c.path in draft ? draft[c.path] || undefined : c.defaultKeys)
  const titles = [...new Set(all.map((c) => c.title))]
  const rows = all.filter((c) => c.title === menu)
  useCancel(close)
  const assign = (target: Command, keys: string) => {
    const next = { ...draft }
    const clash = all.find((c) => c.path !== target.path && keysOf(c) === keys)
    if (clash) next[clash.path] = ''
    if (keys === target.defaultKeys) delete next[target.path]
    else next[target.path] = keys
    setDraft(next)
    setNote(clash ? `${keys} was used by ${clash.title} > ${clash.label}; that command now has no shortcut.` : '')
  }
  const accept = () => {
    const clean = Object.fromEntries(Object.entries(draft).filter(([path, keys]) => all.find((c) => c.path === path)?.defaultKeys !== keys))
    saveShortcutOverrides(clean)
    store.set({ shortcuts: clean, dialog: null })
  }
  return (
    <div className="dialog-backdrop">
      <div className="dialog shortcuts-dialog">
        <div className="dialog-title">Keyboard Shortcuts</div>
        <div className="dialog-body shortcuts-body">
          <div className="shortcuts-head">
            <span className="muted">Application Menu:</span>
            <Dropdown value={menu} options={titles.map((t) => ({ id: t, label: t }))} width={140} onChange={(t) => (setMenu(t), setEditing(null))} />
          </div>
          <div className="shortcuts-table" role="grid" aria-label="Shortcuts">
            <div className="shortcuts-row header">
              <span>Command</span>
              <span>Shortcut</span>
            </div>
            {rows.map((c) => {
              const keys = keysOf(c)
              const changed = keys !== c.defaultKeys
              return (
                <div key={c.path} className={editing === c.path ? 'shortcuts-row editing' : 'shortcuts-row'} role="row">
                  <span>{c.label}</span>
                  <span className="shortcuts-keys">
                    <button
                      className={changed ? 'shortcut-key changed' : 'shortcut-key'}
                      aria-label={`Shortcut for ${c.label}`}
                      onClick={() => setEditing(editing === c.path ? null : c.path)}
                      onKeyDown={(e) => {
                        if (editing !== c.path || MODIFIERS.has(e.key)) return
                        e.preventDefault()
                        e.stopPropagation()
                        if (e.key === 'Escape') return setEditing(null)
                        const combo = formatCombo(e)
                        const parsed = combo ? parseKeys(combo) : null
                        if (!combo || !parsed) return setNote('That key cannot be used as a shortcut.')
                        if (!parsed.meta && !parsed.ctrl && !parsed.alt && !/^F/.test(parsed.code)) return setNote('Shortcuts need ⌘, ⌃ or ⌥, or a function key.')
                        assign(c, combo)
                        setEditing(null)
                      }}
                    >
                      {editing === c.path ? 'Press keys…' : (keys ?? '—')}
                    </button>
                    {changed ? (
                      <button className="small" onClick={() => assign(c, c.defaultKeys ?? '')}>
                        Use Default
                      </button>
                    ) : null}
                    {keys ? (
                      <button className="small" onClick={() => (setDraft({ ...draft, [c.path]: '' }), setNote(''))}>
                        Remove
                      </button>
                    ) : null}
                  </span>
                </div>
              )
            })}
          </div>
          <div className="muted shortcuts-note">{note || 'Click a shortcut, then press the new keys. Changes are saved in this browser.'}</div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={accept}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

import { useMemo, useState } from 'react'
import { store, useApp } from '../../../state/store.ts'
import { commands, type Command } from '../../app/menus.ts'
import { formatCombo, parseKeys } from '../../app/shortcuts.ts'
import { describeUnmapped, dismissUnmappedShortcuts, saveShortcutOverrides, UNMAPPED_REASON, unmappedShortcuts } from '../../app/shortcutOverrides.ts'
import { Dropdown } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

const MODIFIERS: ReadonlySet<string> = new Set(['Meta', 'Control', 'Alt', 'Shift'])

export function KeyboardShortcutsDialog() {
  const saved = useApp((s) => s.shortcuts)
  const keep = useDialogValues()
  const [draft, setDraft] = keep<Record<string, string>>({ ...saved })
  const [menu, setMenu] = useState('File')
  const [editing, setEditing] = useState<string | null>(null)
  const [note, setNote] = useState('')
  const all = useMemo(() => commands(), [])
  const [unmapped, setUnmapped] = useState(() => ({ ...unmappedShortcuts(), ...Object.fromEntries(Object.entries(saved).filter(([id]) => !all.some((c) => c.id === id))) }))
  const keysOf = (c: Command) => (c.id in draft ? draft[c.id] || undefined : c.defaultKeys)
  const titles = [...new Set(all.map((c) => c.title))]
  const rows = all.filter((c) => c.title === menu)
  const assign = (target: Command, keys: string) => {
    const next = { ...draft }
    const clash = all.find((c) => c.id !== target.id && keysOf(c) === keys)
    if (clash) next[clash.id] = ''
    if (keys === target.defaultKeys) delete next[target.id]
    else next[target.id] = keys
    setDraft(next)
    setNote(clash ? `${keys} was used by ${clash.title} > ${clash.label}; that command now has no shortcut.` : '')
  }
  const accept = () => {
    const clean = Object.fromEntries(Object.entries(draft).filter(([id, keys]) => all.find((c) => c.id === id)?.defaultKeys !== keys))
    saveShortcutOverrides(clean)
    store.set({ shortcuts: clean, dialog: null })
  }
  const dismiss = () => {
    const keep = Object.fromEntries(Object.entries(saved).filter(([id]) => all.some((c) => c.id === id)))
    dismissUnmappedShortcuts(keep)
    store.set({ shortcuts: keep })
    setDraft(Object.fromEntries(Object.entries(draft).filter(([id]) => all.some((c) => c.id === id))))
    setUnmapped({})
  }
  return (
    <DialogFrame title="Keyboard Shortcuts" className="shortcuts-dialog" body="dialog-body shortcuts-body" buttons={{ ok: accept }}>
      {Object.keys(unmapped).length ? (
        <div className="shortcuts-unmapped" role="status">
          <span>
            {`${Object.keys(unmapped).length} shortcut${Object.keys(unmapped).length === 1 ? ' from an earlier version is' : 's from an earlier version are'} not in use (${UNMAPPED_REASON}): ${describeUnmapped(unmapped)}.`}
          </span>
          <button className="small" onClick={dismiss}>
            Dismiss
          </button>
        </div>
      ) : null}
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
            <div key={c.id} className={editing === c.id ? 'shortcuts-row editing' : 'shortcuts-row'} role="row">
              <span>{c.label}</span>
              <span className="shortcuts-keys">
                <button
                  className={changed ? 'shortcut-key changed' : 'shortcut-key'}
                  aria-label={`Shortcut for ${c.label}`}
                  onClick={() => setEditing(editing === c.id ? null : c.id)}
                  onKeyDown={(e) => {
                    if (editing !== c.id || MODIFIERS.has(e.key)) return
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
                  {editing === c.id ? 'Press keys…' : (keys ?? '—')}
                </button>
                {changed ? (
                  <button className="small" onClick={() => assign(c, c.defaultKeys ?? '')}>
                    Use Default
                  </button>
                ) : null}
                {keys ? (
                  <button className="small" onClick={() => (setDraft({ ...draft, [c.id]: '' }), setNote(''))}>
                    Remove
                  </button>
                ) : null}
              </span>
            </div>
          )
        })}
      </div>
      <div className="muted shortcuts-note">{note || 'Click a shortcut, then press the new keys. Changes are saved in this browser.'}</div>
    </DialogFrame>
  )
}

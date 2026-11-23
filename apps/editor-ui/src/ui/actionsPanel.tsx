// Window > Actions: Photoshop's Actions panel (the History panel's second tab). Rows are
// sets, actions and steps with a check column that turns steps on and off; an
// expanded step lists its settings. The footer is Stop, Record, Play, New Set, New
// Action and Delete, as in Photoshop.
import { useEffect, useRef, useState } from 'react'
import * as macros from '../core/macros.ts'
import { store, useApp } from '../core/store.ts'
import type { MacroSelection } from '../core/types.ts'
import { useEnter } from './dialogs/frame.tsx'
import { Dropdown, Field, Icon } from './widgets.tsx'

function same(a: MacroSelection | null, b: MacroSelection): boolean {
  return !!a && a.set === b.set && a.macro === b.macro && a.step === b.step
}

export function ActionsPage() {
  const sets = useApp((s) => s.macros)
  const selection = useApp((s) => s.macroSelection)
  const recording = useApp((s) => s.macroRecording)
  const playing = useApp((s) => s.macroPlaying)
  const busy = recording !== null || playing !== null
  const canPlay = !busy && macros.findMacro(selection) !== null
  const listRef = useRef<HTMLDivElement>(null)
  // Keep the selected row (the step being played) in view.
  useEffect(() => {
    const list = listRef.current
    const row = list?.querySelector('.macro-row.active')
    if (!list || !row) return
    const outer = list.getBoundingClientRect()
    const inner = row.getBoundingClientRect()
    if (inner.bottom > outer.bottom) list.scrollTop += inner.bottom - outer.bottom
    else if (inner.top < outer.top) list.scrollTop -= outer.top - inner.top
  }, [selection, sets])

  const row = (sel: MacroSelection, depth: number, expandable: boolean, expanded: boolean, enabled: 'on' | 'off' | 'mixed', label: string, extra?: string) => (
    <div
      key={`${sel.set}/${sel.macro ?? ''}/${sel.step ?? ''}`}
      className={['macro-row', same(selection, sel) ? 'active' : '', sel.macro && sel.macro === playing && !sel.step ? 'playing' : ''].join(' ')}
      onPointerUp={() => macros.select(sel)}
      onDoubleClick={() => sel.macro && !sel.step && !busy && void macros.play()}
    >
      <span
        className={['macro-check', enabled].join(' ')}
        title="Toggle item on/off"
        onPointerUp={(e) => {
          e.stopPropagation()
          macros.toggleEnabled(sel)
        }}
      >
        {enabled !== 'off' ? <Icon name="check" size={11} /> : null}
      </span>
      <span className="macro-indent" style={{ width: depth * 14 }} />
      <span
        className="macro-twisty"
        onPointerUp={(e) => {
          if (!expandable) return
          e.stopPropagation()
          macros.toggleExpanded(sel)
        }}
      >
        {expandable ? <Icon name={expanded ? 'chevronDown' : 'chevronRight'} size={11} /> : null}
      </span>
      {depth === 0 ? <Icon name="folder" size={13} /> : null}
      <span className="macro-label">{label}</span>
      {extra ? <span className="macro-extra">{extra}</span> : null}
      {sel.macro && sel.macro === recording && !sel.step ? <span className="macro-recording-dot" title="Recording" /> : null}
    </div>
  )

  const rows = sets.flatMap((set) => {
    const all = set.macros.flatMap((m) => m.steps)
    const setOn = all.length === 0 || all.every((st) => st.enabled) ? 'on' : all.some((st) => st.enabled) ? 'mixed' : 'off'
    const out = [row({ set: set.id }, 0, true, set.expanded, setOn, set.name)]
    if (!set.expanded) return out
    for (const m of set.macros) {
      const on = m.steps.length === 0 || m.steps.every((st) => st.enabled) ? 'on' : m.steps.some((st) => st.enabled) ? 'mixed' : 'off'
      out.push(row({ set: set.id, macro: m.id }, 1, m.steps.length > 0, m.expanded, on, m.name))
      if (!m.expanded) continue
      for (const st of m.steps) {
        const details = macros.stepDetails(st.cmd)
        out.push(row({ set: set.id, macro: m.id, step: st.id }, 2, details.length > 0, st.expanded, st.enabled ? 'on' : 'off', st.label))
        if (st.expanded) {
          for (const line of details) {
            out.push(
              <div key={`${st.id}/${line}`} className="macro-detail">
                {line}
              </div>,
            )
          }
        }
      }
    }
    return out
  })

  return (
    <>
      <div className="macro-list" ref={listRef}>{rows.length > 0 ? rows : <div className="empty">No actions. Click New Action to record one.</div>}</div>
      <footer className="channels-footer macro-footer">
        <span className={busy ? '' : 'disabled'} title="Stop playing/recording" onPointerUp={() => busy && macros.stop()}>
          <Icon name="stop" size={13} />
        </span>
        <span className={recording ? 'macro-record on' : busy ? 'macro-record disabled' : 'macro-record'} title="Begin recording" onPointerUp={() => !busy && macros.startRecording()}>
          <Icon name="record" size={13} />
        </span>
        <span className={canPlay ? '' : 'disabled'} title="Play selection" onPointerUp={() => canPlay && void macros.play()}>
          <Icon name="play" size={13} />
        </span>
        <span className={busy ? 'disabled' : ''} title="Create new set" onPointerUp={() => !busy && macros.newSet()}>
          <Icon name="folder" size={14} />
        </span>
        <span className={busy ? 'disabled' : ''} title="Create new action" onPointerUp={() => !busy && store.set({ dialog: 'newAction' })}>
          <Icon name="plus" size={14} />
        </span>
        <span className={selection && !playing ? '' : 'disabled'} title="Delete" onPointerUp={() => macros.deleteSelected()}>
          <Icon name="trash" size={14} />
        </span>
      </footer>
    </>
  )
}

// Actions panel > Create new action: name it, then Record starts recording at once.
export function NewActionDialog() {
  const sets = useApp((s) => s.macros)
  const selection = useApp((s) => s.macroSelection)
  const [name, setName] = useState(() => `Action ${sets.reduce((n, s) => n + s.macros.length, 0) + 1}`)
  const [setId, setSetId] = useState(() => selection?.set ?? sets[0]?.id ?? '')
  const close = () => store.set({ dialog: null })
  const record = () => {
    if (!name.trim()) return
    close()
    if (setId) store.set({ macroSelection: { set: setId } })
    macros.newMacro(name.trim())
  }
  useEnter(record)
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">New Action</div>
        <div className="dialog-body column">
          <div className="dialog-form">
            <Field label="Name:">
              <input value={name} autoFocus onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
            </Field>
            {sets.length > 0 ? (
              <Field label="Set:">
                <Dropdown value={setId} options={sets.map((s) => ({ id: s.id, label: s.name }))} width={180} onChange={setSetId} />
              </Field>
            ) : null}
          </div>
        </div>
        <div className="dialog-actions">
          <button className="primary" disabled={!name.trim()} onPointerUp={record}>
            Record
          </button>
          <button onPointerUp={close}>Cancel</button>
        </div>
      </div>
    </div>
  )
}

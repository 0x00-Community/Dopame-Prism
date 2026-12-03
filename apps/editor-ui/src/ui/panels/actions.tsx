import { useEffect, useRef } from 'react'
import { macros, transformOpen, workspaceOpen } from '../../actions/index.ts'
import { store, useApp } from '../../state/store.ts'
import type { MacroSelection } from '../../model/types.ts'
import { Icon } from '../widgets/widgets.tsx'

function same(a: MacroSelection | null, b: MacroSelection): boolean {
  return !!a && a.set === b.set && a.macro === b.macro && a.step === b.step
}

export function ActionsPage() {
  const sets = useApp((s) => s.macros)
  const selection = useApp((s) => s.macroSelection)
  const recording = useApp((s) => s.macroRecording)
  const playing = useApp((s) => s.macroPlaying)
  const busy = recording !== null || playing !== null
  const workspace = useApp((s) => workspaceOpen(s) !== null || transformOpen(s) !== null)
  const canPlay = !busy && !workspace && macros.findMacro(selection) !== null
  const listRef = useRef<HTMLDivElement>(null)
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
      onClick={() => macros.select(sel)}
      onDoubleClick={() => sel.macro && !sel.step && !busy && void macros.play()}
    >
      <span
        className={['macro-check', enabled].join(' ')}
        title="Toggle item on/off"
        onClick={(e) => {
          e.stopPropagation()
          macros.toggleEnabled(sel)
        }}
      >
        {enabled !== 'off' ? <Icon name="check" size={11} /> : null}
      </span>
      <span className="macro-indent" style={{ width: depth * 14 }} />
      <span
        className="macro-twisty"
        onClick={(e) => {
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
        <span className={busy ? '' : 'disabled'} title="Stop playing/recording" onClick={() => busy && macros.stop()}>
          <Icon name="stop" size={13} />
        </span>
        <span
          className={recording ? 'macro-record on' : busy ? 'macro-record disabled' : 'macro-record'}
          title="Begin recording"
          onClick={() => !busy && macros.startRecording()}
        >
          <Icon name="record" size={13} />
        </span>
        <span className={canPlay ? '' : 'disabled'} title="Play selection" onClick={() => canPlay && void macros.play()}>
          <Icon name="play" size={13} />
        </span>
        <span className={busy ? 'disabled' : ''} title="Create new set" onClick={() => !busy && macros.newSet()}>
          <Icon name="folder" size={14} />
        </span>
        <span className={busy ? 'disabled' : ''} title="Create new action" onClick={() => !busy && store.set({ dialog: 'newAction' })}>
          <Icon name="plus" size={14} />
        </span>
        <span className={selection && !playing ? '' : 'disabled'} title="Delete" onClick={() => macros.deleteSelected()}>
          <Icon name="trash" size={14} />
        </span>
      </footer>
    </>
  )
}

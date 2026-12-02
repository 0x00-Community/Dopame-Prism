import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import { floatingPanels } from '../../../state/panels.ts'
import { store, useApp, useDoc } from '../../../state/store.ts'
import { Dropdown, Field, Icon } from '../../widgets/widgets.tsx'
import type { ToolOptionsProps } from './common.tsx'

export function NoteOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const author = useApp((s) => s.noteAuthor)
  const doc = useDoc()
  const notes = doc?.snapshot.annotations?.notes ?? []
  return (
    <>
      <Field label="Author:">
        <input className="options-input" aria-label="Author" value={author} placeholder="Name" onChange={(e) => store.set({ noteAuthor: e.target.value })} onKeyDown={(e) => e.stopPropagation()} />
      </Field>
      <button className="small" disabled={!notes.length} onClick={() => actions.annotations.clearNotes()}>
        Clear All
      </button>
      <button className="icon-button" title="Toggle the Notes panel" aria-label="Toggle the Notes panel" onClick={() => store.set((s) => ({ panels: floatingPanels(s, 'notes', !s.panels.notes) }))}>
        <Icon name="note" size={14} />
      </button>
    </>
  )
}

export function CountOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const doc = useDoc()
  const active = useApp((s) => s.countGroup)
  const groups = doc?.snapshot.annotations?.counts ?? []
  const group = groups[active]
  const names = groups.length ? groups.map((g, i) => ({ id: String(i), label: g.name })) : [{ id: '0', label: 'Count Group 1' }]
  return (
    <>
      <Field label="Count:">
        <span className="field-static">{group?.points.length ?? 0}</span>
      </Field>
      <Dropdown<string> value={String(Math.min(active, names.length - 1))} options={names} width={150} onChange={(v) => store.set({ countGroup: Number(v) })} />
      <button
        className={group?.visible === false ? 'icon-button' : 'icon-button on'}
        title="Toggle count group visibility"
        aria-label="Count group visible"
        aria-pressed={group?.visible !== false}
        disabled={!group}
        onClick={() => actions.annotations.updateCountGroup({ visible: group?.visible === false })}
      >
        <Icon name="eye" size={14} />
      </button>
      <button className="icon-button" title="Create a new count group" aria-label="New count group" onClick={() => actions.annotations.newCountGroup()}>
        <Icon name="plus" size={14} />
      </button>
      <button className="small" disabled={!group?.points.length} onClick={() => actions.annotations.clearCount()}>
        Clear
      </button>
      <span className="options-note muted">Click to count · Option-click a number to remove it</span>
    </>
  )
}

export function ColorSamplerOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  return (
    <>
      <button className="small" onClick={() => store.set({ samplers: [] })}>
        Clear All
      </button>
      <span className="muted">Click to add (up to 4) · Option-click to delete · values in Window › Info</span>
    </>
  )
}

export function EyedropperOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const eyedrop = useApp((s) => s.eyedropper)
  return (
    <>
      <Field label="Sample Size:">
        <Dropdown<string>
          value={String(eyedrop.size)}
          options={[1, 3, 5, 11, 31, 51, 101].map((n) => ({ id: String(n), label: n === 1 ? 'Point Sample' : `${n} by ${n} Average` }))}
          width={150}
          onChange={(v) => store.set((s) => ({ eyedropper: { ...s.eyedropper, size: Number(v) } }))}
        />
      </Field>
      <Field label="Sample:">
        <Dropdown<'all' | 'layer'>
          value={eyedrop.source}
          options={[
            { id: 'all', label: 'All Layers' },
            { id: 'layer', label: 'Current Layer' },
          ]}
          width={120}
          onChange={(source) => store.set((s) => ({ eyedropper: { ...s.eyedropper, source } }))}
        />
      </Field>
    </>
  )
}

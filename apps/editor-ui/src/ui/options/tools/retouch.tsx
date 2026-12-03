import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, Field, Icon, Slider } from '../../widgets/widgets.tsx'
import { SizeField, type ToolOptionsProps } from './common.tsx'

export function RemoveOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const brush = useApp((s) => s.brush)
  const removeOpts = useApp((s) => s.remove)
  const removeDraft = useApp((s) => s.removeDraft)
  return (
    <>
      <SizeField size={brush.size} />
      <Check label="Sample All Layers" checked={removeOpts.sampleAll} onChange={(sampleAll) => store.set((s) => ({ remove: { ...s.remove, sampleAll } }))} />
      <Check label="Remove after each stroke" checked={removeOpts.eachStroke} onChange={(eachStroke) => store.set((s) => ({ remove: { ...s.remove, eachStroke } }))} />
      {removeDraft && !removeDraft.live ? (
        <>
          <span className="grow" />
          <button className="small" title="Cancel (Esc)" onPointerUp={() => actions.cancelRemove()}>
            <Icon name="x" size={13} />
          </button>
          <button className="small primary" title="Remove (Enter)" onPointerUp={() => actions.commitRemove()}>
            <Icon name="check" size={13} />
          </button>
        </>
      ) : null}
    </>
  )
}

function AdaptFields({ structure, color, onChange }: { structure: number; color: number; onChange: (patch: { structure?: number; color?: number }) => void }) {
  return (
    <>
      <Field label="Structure:">
        <Slider value={structure} min={1} max={7} format={String} onChange={(v) => onChange({ structure: Math.round(v) })} width={80} />
        <span className="field-static">{structure}</span>
      </Field>
      <Field label="Color:">
        <Slider value={color} min={0} max={10} format={String} onChange={(v) => onChange({ color: Math.round(v) })} width={80} />
        <span className="field-static">{color}</span>
      </Field>
    </>
  )
}

export function PatchOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const patch = useApp((s) => s.patch)
  const set = (next: Partial<typeof patch>) => store.set((s) => ({ patch: { ...s.patch, ...next } }))
  return (
    <>
      <Field label="Patch:">
        <Dropdown<'normal' | 'content_aware'>
          value={patch.kind}
          options={[
            { id: 'normal', label: 'Normal' },
            { id: 'content_aware', label: 'Content-Aware' },
          ]}
          width={130}
          onChange={(kind) => set({ kind })}
        />
      </Field>
      {patch.kind === 'content_aware' ? (
        <AdaptFields structure={patch.structure} color={patch.color} onChange={set} />
      ) : (
        <>
          <Check label="Source" checked={patch.mode === 'source'} onChange={() => set({ mode: 'source' })} />
          <Check label="Destination" checked={patch.mode === 'destination'} onChange={() => set({ mode: 'destination' })} />
        </>
      )}
    </>
  )
}

export function ContentAwareMoveOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const caMove = useApp((s) => s.caMove)
  const set = (next: Partial<typeof caMove>) => store.set((s) => ({ caMove: { ...s.caMove, ...next } }))
  return (
    <>
      <Field label="Mode:">
        <Dropdown<'move' | 'extend'>
          value={caMove.mode}
          options={[
            { id: 'move', label: 'Move' },
            { id: 'extend', label: 'Extend' },
          ]}
          width={100}
          onChange={(mode) => set({ mode })}
        />
      </Field>
      <AdaptFields structure={caMove.structure} color={caMove.color} onChange={set} />
      <span className="muted">Select the object, then drag it; the hole is filled content-aware</span>
    </>
  )
}

export function RedEyeOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const redEye = useApp((s) => s.redEye)
  return (
    <>
      <Field label="Pupil Size:">
        <Slider
          value={redEye.pupil}
          min={1}
          max={100}
          format={(v) => `${v}%`}
          onChange={(pupil) => store.set((s) => ({ redEye: { ...s.redEye, pupil } }))}
          width={90}
        />
      </Field>
      <Field label="Darken Amount:">
        <Slider
          value={redEye.darken}
          min={1}
          max={100}
          format={(v) => `${v}%`}
          onChange={(darken) => store.set((s) => ({ redEye: { ...s.redEye, darken } }))}
          width={90}
        />
      </Field>
    </>
  )
}

import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp, useDoc } from '../../../state/store.ts'
import { Field, Icon, NumberField } from '../../widgets/widgets.tsx'
import { ViewButtons, type ToolOptionsProps } from './common.tsx'

export function ZoomOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const zoomOut = useApp((s) => s.zoomOut)
  return (
    <>
      <span className="segmented">
        <button className={zoomOut ? '' : 'on'} title="Zoom in" onClick={() => store.set({ zoomOut: false })}>
          <Icon name="zoom" size={14} />
        </button>
        <button className={zoomOut ? 'on' : ''} title="Zoom out" onClick={() => store.set({ zoomOut: true })}>
          <Icon name="zoomOut" size={14} />
        </button>
      </span>
      <span className="options-divider" />
      <ViewButtons />
      <span className="options-note muted">⌥ toggles zoom in / out</span>
    </>
  )
}

export function HandOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  return <ViewButtons />
}

export function RotateViewOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const doc = useDoc()
  const angle = doc?.view.rotation ?? 0
  return (
    <>
      <Field label="Rotation Angle:">
        <NumberField label="Rotation Angle" value={angle} min={-180} max={180} step={1} unit="°" onChange={(v) => actions.setRotation(v)} />
      </Field>
      <button className="small" disabled={!doc || angle === 0} onClick={() => actions.resetRotation()}>
        Reset View
      </button>
      <span className="options-note muted">Drag to rotate the view · Shift snaps to 15° · Esc resets</span>
    </>
  )
}

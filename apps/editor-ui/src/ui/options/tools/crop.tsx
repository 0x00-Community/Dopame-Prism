import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, Field, Icon, NumberField } from '../../widgets/widgets.tsx'
import type { ToolOptionsProps } from './common.tsx'

export function CropOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const crop = useApp((s) => s.crop)
  const cropDelete = useApp((s) => s.cropDelete)
  const cropRatio = useApp((s) => s.cropRatio)
  return (
    <>
      <Field label="Ratio:">
        <Dropdown<string>
          value={cropRatio}
          options={[
            { id: 'free', label: 'Ratio (free)' },
            { id: 'original', label: 'Original Ratio' },
            { id: '1:1', label: '1 : 1 (Square)' },
            { id: '4:5', label: '4 : 5 (8 : 10)' },
            { id: '5:7', label: '5 : 7' },
            { id: '2:3', label: '2 : 3 (4 : 6)' },
            { id: '3:2', label: '3 : 2' },
            { id: '16:9', label: '16 : 9' },
            { id: '9:16', label: '9 : 16' },
          ]}
          width={130}
          onChange={(cropRatio) => store.set({ cropRatio })}
        />
      </Field>
      <button className="small" disabled={cropRatio === 'free'} onClick={() => store.set({ cropRatio: 'free' })}>
        Clear
      </button>
      <span className="field-static">{crop ? `${crop.w} × ${crop.h} px` : ''}</span>
      <span className="options-divider" />
      <Check label="Delete Cropped Pixels" checked={cropDelete} onChange={(v) => store.set({ cropDelete: v })} />
      <span className="grow" />
      <button className="small" title="Cancel the current crop (Esc)" onPointerUp={() => actions.cancelCrop()}>
        <Icon name="x" size={13} />
      </button>
      <button className="small primary" title="Commit the current crop (Enter)" onPointerUp={() => actions.commitCrop()}>
        <Icon name="check" size={13} />
      </button>
    </>
  )
}

export function PerspectiveCropOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const quad = useApp((s) => s.perspCrop)
  const size = useApp((s) => s.perspSize)
  const auto = quad ? actions.perspectiveCropSize(quad) : null
  const shown = size ?? auto
  return (
    <>
      <Field label="W:">
        <NumberField label="Width" value={shown?.w ?? 0} min={1} max={16384} unit="px" onChange={(w) => store.set({ perspSize: { w, h: shown?.h ?? w } })} />
      </Field>
      <Field label="H:">
        <NumberField label="Height" value={shown?.h ?? 0} min={1} max={16384} unit="px" onChange={(h) => store.set({ perspSize: { w: shown?.w ?? h, h } })} />
      </Field>
      <button className="small" disabled={!size} onClick={() => store.set({ perspSize: null })}>
        Clear
      </button>
      <button className="small" disabled={!quad} onClick={() => actions.commitPerspectiveCrop()}>
        ✓
      </button>
      <button className="small" disabled={!quad} onClick={() => actions.setPerspectiveCrop(null)}>
        ✗
      </button>
      <span className="options-note muted">Drag a box, then drag its corners onto the plane · Enter crops · Esc cancels</span>
    </>
  )
}

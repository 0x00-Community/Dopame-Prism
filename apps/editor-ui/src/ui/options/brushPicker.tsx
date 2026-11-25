import { useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { store } from '../../state/store.ts'
import { BrushPresetList } from '../panels/brushes.tsx'
import { tipPixels } from '../widgets/brushStroke.tsx'
import { Popover, type PopoverAnchor } from '../widgets/popover.tsx'
import { Field, Icon, ImageCanvas, Slider } from '../widgets/widgets.tsx'

export function BrushPicker({ brush }: { brush: PickerBrush }) {
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  return (
    <span className="brush-picker" ref={ref}>
      <span className={open ? 'brush-preview open' : 'brush-preview'} title="Click to open the Brush Preset picker" onPointerDown={() => setOpen(!open)}>
        <ImageCanvas width={22} height={22} data={tipPixels(22, brush)} />
        <span className="mono">{brush.size}</span>
        <Icon name="chevronDown" size={10} />
      </span>
      {open ? <BrushPickerPopover brush={brush} anchor={ref} onClose={() => setOpen(false)} /> : null}
    </span>
  )
}

export type PickerBrush = { size: number; hardness: number; angle: number; roundness: number; spacing: number }

export function BrushPickerPopover({ brush, anchor, onClose }: { brush: PickerBrush; anchor: PopoverAnchor; onClose: () => void }) {
  return (
    <Popover anchor={anchor} gap={4} onClose={onClose} className="brush-popover">
      <div className="brush-popover-tip">
        <ImageCanvas width={96} height={96} data={tipPixels(96, brush)} />
      </div>
      <div className="rows">
        <Field label="Size:">
          <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={150} />
        </Field>
        <Field label="Hardness:">
          <Slider
            value={Math.round(brush.hardness * 100)}
            min={0}
            max={100}
            format={(v) => `${v}%`}
            onChange={(v) => actions.adjustBrush({ hardness: v / 100 })}
            width={150}
          />
        </Field>
        <Field label="Angle:">
          <Slider value={brush.angle} min={-180} max={180} format={(v) => `${v}°`} onChange={(v) => actions.adjustBrush({ angle: v })} width={150} />
        </Field>
        <Field label="Roundness:">
          <Slider
            value={Math.round(brush.roundness * 100)}
            min={1}
            max={100}
            format={(v) => `${v}%`}
            onChange={(v) => actions.adjustBrush({ roundness: v / 100 })}
            width={150}
          />
        </Field>
        <Field label="Spacing:">
          <Slider
            value={Math.round(brush.spacing * 100)}
            min={1}
            max={1000}
            format={(v) => `${v}%`}
            onChange={(v) => actions.adjustBrush({ spacing: v / 100 })}
            width={150}
          />
        </Field>
      </div>
      <div className="brush-popover-presets">
        <BrushPresetList height={240} />
        <button
          className="icon-button"
          title="Create a new brush preset"
          aria-label="New brush preset"
          onClick={() => store.set({ dialog: 'newBrushPreset' })}
        >
          <Icon name="plus" size={14} />
        </button>
      </div>
    </Popover>
  )
}

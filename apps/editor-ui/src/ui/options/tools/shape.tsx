import { useLayoutEffect, useRef, useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { allShapes } from '../../../state/presets/customShapes.ts'
import { store, useApp } from '../../../state/store.ts'
import { Popover } from '../../widgets/popover.tsx'
import { ShapeGrid, ShapeIcon } from '../../widgets/shapeGrid.tsx'
import { ShapeStyleControls, useShapeTarget } from '../../widgets/shapeStyle.tsx'
import { Field, Icon } from '../../widgets/widgets.tsx'
import type { ToolOptionsProps } from './common.tsx'

export function ShapeOptions({ tool, onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const target = useShapeTarget()
  return (
    <>
      <span className="segmented compact">
        <span className="active" title="Shape layer">
          Shape
        </span>
      </span>
      <ShapeStyleControls target={target} />
      <span className="muted">{target.layer ? 'Editing the selected shape layer' : tool === 'lineShape' ? 'Shift: 45° steps' : 'Shift: square / circle · Option: from the center'}</span>
    </>
  )
}

export function CustomShapeOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const user = useApp((s) => s.userShapes)
  useApp((s) => s.customShape)
  const [open, setOpen] = useState(false)
  const anchor = useRef<HTMLButtonElement>(null)
  const current = actions.currentCustomShape()
  const shapes = allShapes(user)
  return (
    <>
      <Field label="Shape:">
        <span className="shape-picker-anchor">
          <button ref={anchor} className="small shape-picker-button" aria-label="Custom shape" aria-haspopup="true" onClick={() => setOpen(!open)}>
            <ShapeIcon shape={current} size={18} />
            <span>{current.name}</span>
            <Icon name="chevronDown" size={12} />
          </button>
          {open ? (
            <Popover anchor={anchor} onClose={() => setOpen(false)} className="shape-picker">
              <ShapeGrid
                shapes={shapes}
                current={current.id}
                onPick={(shape, e) => {
                  if (e.altKey && shape.user) actions.deleteCustomShape(shape.id)
                  else store.set({ customShape: shape.id })
                  if (!e.altKey) setOpen(false)
                }}
              />
            </Popover>
          ) : null}
        </span>
      </Field>
      <span className="options-note muted">Fill: foreground color · Shift keeps proportions · ⌥ draws from the centre</span>
    </>
  )
}

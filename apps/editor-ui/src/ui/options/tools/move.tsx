import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, Icon } from '../../widgets/widgets.tsx'
import type { ToolOptionsProps } from './common.tsx'

export function MoveOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const moveOptions = useApp((s) => s.moveOptions)
  return (
    <>
      <Check label="Auto-Select:" checked={moveOptions.auto} onChange={(auto) => store.set((s) => ({ moveOptions: { ...s.moveOptions, auto } }))} />
      <Dropdown<'layer' | 'group'>
        value={moveOptions.target}
        options={[
          { id: 'layer', label: 'Layer' },
          { id: 'group', label: 'Group' },
        ]}
        width={84}
        onChange={(target) => store.set((s) => ({ moveOptions: { ...s.moveOptions, target } }))}
      />
      <span className="options-divider" />
      <span className="options-group" title="Align layers (to the selection when there is one)">
        <button className="icon-button" title="Align left edges" onClick={() => actions.alignLayers('left')}>
          <Icon name="alignLeft" size={14} />
        </button>
        <button className="icon-button" title="Align horizontal centers" onClick={() => actions.alignLayers('hcenter')}>
          <Icon name="alignCenter" size={14} />
        </button>
        <button className="icon-button" title="Align right edges" onClick={() => actions.alignLayers('right')}>
          <Icon name="alignRight" size={14} />
        </button>
        <button className="icon-button rot90" title="Align top edges" onClick={() => actions.alignLayers('top')}>
          <Icon name="alignLeft" size={14} />
        </button>
        <button className="icon-button rot90" title="Align vertical centers" onClick={() => actions.alignLayers('vcenter')}>
          <Icon name="alignCenter" size={14} />
        </button>
        <button className="icon-button rot90" title="Align bottom edges" onClick={() => actions.alignLayers('bottom')}>
          <Icon name="alignRight" size={14} />
        </button>
      </span>
      <span className="options-group" title="Distribute three or more layers">
        <button className="icon-button" title="Distribute horizontal centers" onClick={() => actions.distributeLayers('hcenter')}>
          <Icon name="alignJustify" size={14} />
        </button>
        <button className="icon-button rot90" title="Distribute vertical centers" onClick={() => actions.distributeLayers('vcenter')}>
          <Icon name="alignJustify" size={14} />
        </button>
      </span>
      <span className="options-divider" />
      <span className="options-note muted">⌘-drag toggles Auto-Select · Shift constrains</span>
    </>
  )
}

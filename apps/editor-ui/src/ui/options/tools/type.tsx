import { useLayoutEffect } from 'react'
import * as actions from '../../../actions/index.ts'
import { floatingPanels } from '../../../state/panels.ts'
import { isVerticalTypeTool, store, useApp, useDoc } from '../../../state/store.ts'
import { Icon } from '../../widgets/widgets.tsx'
import { TypeOptions } from '../typeOptions.tsx'
import type { ToolOptionsProps } from './common.tsx'

function TextOrientationToggle() {
  const vertical = useApp((s) => {
    const layer = s.textEdit ? null : store.doc?.activeLayer
    return s.textEdit ? !!s.textEdit.spec.vertical : layer?.kind === 'text' ? !!layer.text?.vertical : isVerticalTypeTool(s.tool)
  })
  return (
    <button
      className={vertical ? 'icon-button on rot90' : 'icon-button rot90'}
      title="Toggle text orientation"
      aria-label="Toggle text orientation"
      aria-pressed={vertical}
      onClick={() => actions.toggleTextOrientation()}
    >
      <Icon name="type" size={14} />
    </button>
  )
}

export function TypeToolOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  useDoc()
  return (
    <>
      <TextOrientationToggle />
      <TypeOptions />
      <button
        className="icon-button"
        title="Toggle the Character and Paragraph panels"
        onClick={() => store.set((s) => ({ panels: floatingPanels(s, 'type', !s.panels.type) }))}
      >
        <Icon name="type" size={14} />
      </button>
    </>
  )
}

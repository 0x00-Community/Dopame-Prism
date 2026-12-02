import { useLayoutEffect, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp } from '../../state/store.ts'
import { Icon } from '../widgets/widgets.tsx'
import { TOOLS } from '../app/toolDefs.ts'
import { ToolPresetPicker } from '../panels/toolPresets.tsx'
import { OverflowStrip } from './overflow.tsx'
import { MODAL_OPTIONS, SelectMaskOptions } from './modalOptions.tsx'
import { TOOL_DESCRIPTORS } from '../tools/index.ts'

export function OptionsBar() {
  return (
    <OverflowStrip>{(measure) => <OptionsBody onLayout={measure} />}</OverflowStrip>
  )
}

function OptionsBody({ onLayout }: { onLayout: () => void }) {
  useLayoutEffect(onLayout)
  const tool = useApp((s) => s.tool)
  const modal = useApp((s) => actions.activeModal(s, (m) => m.id in MODAL_OPTIONS)?.id ?? null)
  const sm = useApp((s) => s.selectMask !== null)
  const [chip, setChip] = useState<{ x: number; y: number } | null>(null)
  const def = TOOLS.find((t) => t.id === tool)
  const Modal = modal ? MODAL_OPTIONS[modal]! : null
  if (sm) return <SelectMaskOptions onLayout={onLayout} />
  if (Modal) return <Modal onLayout={onLayout} />
  const Options = TOOL_DESCRIPTORS[tool].Options
  return (
    <div className="options-bar">
      <span
        className="options-tool"
        title={`${def?.label ?? ''} — tool presets`}
        onPointerDown={(e) => {
          const r = e.currentTarget.getBoundingClientRect()
          setChip({ x: r.x, y: r.bottom + 2 })
        }}
      >
        {def ? <Icon name={def.icon} size={16} /> : null}
        <Icon name="chevronDown" size={10} />
      </span>
      {chip ? <ToolPresetPicker anchor={chip} onClose={() => setChip(null)} /> : null}
      <span className="options-divider" />
      <Options tool={tool} onLayout={onLayout} />
    </div>
  )
}

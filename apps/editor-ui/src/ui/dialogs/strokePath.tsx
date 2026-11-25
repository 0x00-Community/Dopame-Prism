import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import type { StrokePathTool } from '../../actions/paths.ts'
import { Check, Dropdown, Field } from '../widgets/widgets.tsx'
import { close, useEnter } from './frame.tsx'

const TOOLS: readonly { id: StrokePathTool; label: string }[] = [
  { id: 'brush', label: 'Brush' },
  { id: 'pencil', label: 'Pencil' },
  { id: 'eraser', label: 'Eraser' },
]

export function StrokePathDialog() {
  const [tool, setTool] = useState<StrokePathTool>('brush')
  const [simulate, setSimulate] = useState(false)
  const ok = () => {
    close()
    actions.strokePath(undefined, tool, simulate)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Stroke Path</div>
        <div className="dialog-body column">
          <Field label="Tool:">
            <Dropdown value={tool} options={TOOLS} onChange={setTool} width={160} />
          </Field>
          <Check label="Simulate Pressure" checked={simulate} onChange={setSimulate} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

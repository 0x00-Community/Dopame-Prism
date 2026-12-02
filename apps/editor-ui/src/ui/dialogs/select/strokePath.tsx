import * as actions from '../../../actions/index.ts'
import type { StrokePathTool } from '../../../actions/index.ts'
import { Check, Dropdown, Field } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

const TOOLS: readonly { id: StrokePathTool; label: string }[] = [
  { id: 'brush', label: 'Brush' },
  { id: 'pencil', label: 'Pencil' },
  { id: 'eraser', label: 'Eraser' },
]

export function StrokePathDialog() {
  const keep = useDialogValues()
  const [tool, setTool] = keep<StrokePathTool>('brush')
  const [simulate, setSimulate] = keep(false)
  const ok = () => {
    close()
    actions.strokePath(undefined, tool, simulate)
  }
  return (
    <DialogFrame title="Stroke Path" buttons={{ ok }}>
      <Field label="Tool:">
        <Dropdown value={tool} options={TOOLS} onChange={setTool} width={160} />
      </Field>
      <Check label="Simulate Pressure" checked={simulate} onChange={setSimulate} />
    </DialogFrame>
  )
}

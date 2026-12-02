import { useApp } from '../../../state/store.ts'
import { createToolPreset, uniquePresetName } from '../../../actions/index.ts'
import { close, DialogFrame } from '../frame.tsx'
import { TOOLS } from '../../app/toolDefs.ts'
import { Check, Field } from '../../widgets/widgets.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

const PAINTING = new Set(['brush', 'pencil', 'colorReplace', 'bucket', 'gradient', 'rectangle', 'roundedRect', 'ellipseShape', 'triangleShape', 'polygonShape', 'lineShape', 'customShape', 'type', 'verticalType'])

export function NewToolPresetDialog() {
  const tool = useApp((s) => s.tool)
  const label = TOOLS.find((t) => t.id === tool)?.label ?? 'Tool'
  const keep = useDialogValues()
  const [name, setName] = keep(() => uniquePresetName(`${label} 1`))
  const [color, setColor] = keep(false)
  const ok = () => {
    const trimmed = name.trim()
    if (!trimmed) return
    close()
    createToolPreset(uniquePresetName(trimmed), color && PAINTING.has(tool))
  }
  return (
    <DialogFrame title="New Tool Preset" body="dialog-body column adjust" buttons={{ ok: { run: ok, disabled: !name.trim() } }}>
      <Field label="Name:">
        <input className="dialog-input" aria-label="Preset name" autoFocus value={name} onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
      </Field>
      {PAINTING.has(tool) ? <Check label="Include Color" checked={color} onChange={setColor} /> : null}
    </DialogFrame>
  )
}

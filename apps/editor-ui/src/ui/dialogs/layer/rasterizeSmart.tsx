import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { DialogFrame } from '../frame.tsx'

export function RasterizeSmartDialog() {
  const prompt = useApp((s) => s.rasterizePrompt)
  const close = () => store.set({ dialog: null, rasterizePrompt: null })
  if (!prompt) return null
  const rasterize = () => {
    close()
    actions.rasterizeType(prompt.layer)
  }
  return (
    <DialogFrame title="Dopame Prism" label="Smart object not directly editable" alert body="dialog-body" buttons={{ ok: { label: 'Rasterize', run: rasterize }, cancel: close }}>
      <p className="save-changes-text">Could not complete your request because the smart object “{prompt.name}” is not directly editable.</p>
      <p className="muted">
        Rasterize it before {prompt.before}? Its contents will no longer be editable{prompt.link ? `, and the link to “${prompt.link}” will not be kept` : ''}. Edit ▸ Undo brings the smart object back.
      </p>
    </DialogFrame>
  )
}

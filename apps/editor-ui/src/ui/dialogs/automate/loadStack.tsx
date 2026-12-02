import { loadFilesIntoStack } from '../../../actions/index.ts'
import { Check } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function LoadStackDialog() {
  const keep = useDialogValues()
  const [align, setAlign] = keep(false)
  const run = () => {
    close()
    void loadFilesIntoStack(align)
  }
  return (
    <DialogFrame title="Load Layers" body="dialog-body column adjust" buttons={{ ok: { label: 'Browse…', run } }}>
      <span className="muted">Choose the source files after Browse. Each file becomes one layer, named after the file, in a new document as large as the largest image.</span>
      <Check label="Attempt to Automatically Align Source Images" checked={align} onChange={setAlign} />
    </DialogFrame>
  )
}

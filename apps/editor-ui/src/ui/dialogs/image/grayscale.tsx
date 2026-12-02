import * as actions from '../../../actions/index.ts'
import { DialogFrame, close } from '../frame.tsx'

export function GrayscaleDialog() {
  const discard = () => {
    close()
    actions.setColorMode('gray')
  }
  return (
    <DialogFrame title="Grayscale" buttons={{ ok: { label: 'Discard', run: discard } }}>
      <p className="dialog-message">Discard color information?</p>
      <p className="muted dialog-message">Converting keeps every layer and replaces each color with its gray value (30 % red, 59 % green, 11 % blue).</p>
    </DialogFrame>
  )
}

import { photomerge } from '../../../actions/index.ts'
import { Check } from '../../widgets/widgets.tsx'
import { DialogFrame, close, Radios } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function PhotomergeDialog() {
  const keep = useDialogValues()
  const [blend, setBlend] = keep(true)
  const run = () => {
    close()
    void photomerge(blend)
  }
  return (
    <DialogFrame title="Photomerge" body="dialog-body column adjust" buttons={{ ok: { label: 'Browse…', run } }}>
      <span className="dialog-section">Layout</span>
      <Radios<'reposition'> value="reposition" options={[{ id: 'reposition', label: 'Reposition' }]} onChange={() => undefined} />
      <span className="dialog-section">Source Files</span>
      <span className="muted">Choose two or more overlapping photos after Browse; they are aligned by moving only, the canvas grows to hold all of them, and each seam is blended with a layer mask.</span>
      <Check label="Blend Images Together" checked={blend} onChange={setBlend} />
    </DialogFrame>
  )
}

import * as actions from '../../../actions/index.ts'
import { fitSize } from '../../../actions/index.ts'
import { useDoc } from '../../../state/store.ts'
import { Check, Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function FitImageDialog() {
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const keep = useDialogValues()
  const [maxW, setMaxW] = keep(w)
  const [maxH, setMaxH] = keep(h)
  const [enlarge, setEnlarge] = keep(false)
  const out = fitSize(w, h, maxW, maxH, enlarge)
  const ok = () => {
    close()
    if (out.width !== w || out.height !== h) actions.resizeImage(out.width, out.height, 'bicubic')
  }
  return (
    <DialogFrame title="Fit Image" body="dialog-body column adjust" buttons={{ ok }}>
      <span className="dialog-section">Constrain Within</span>
      <Field label="Width:">
        <NumberField label="Fit width" value={maxW} min={1} max={300000} width={80} onChange={setMaxW} />
        <span className="muted">pixels</span>
      </Field>
      <Field label="Height:">
        <NumberField label="Fit height" value={maxH} min={1} max={300000} width={80} onChange={setMaxH} />
        <span className="muted">pixels</span>
      </Field>
      <Check label="Don’t Enlarge" checked={!enlarge} onChange={(v) => setEnlarge(!v)} />
      <span className="muted">
        {w} × {h} px → {out.width} × {out.height} px (Bicubic)
      </span>
    </DialogFrame>
  )
}

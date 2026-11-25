import type { FilterPreview } from '../../../model/types.ts'
import { Field, Slider } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'
import { RADIUS_MIN, RADIUS_MAX, clampFloat, useFilterPreview, RadiusField } from './shared.tsx'
import { useSticky } from '../../hooks/sticky.ts'

export function UnsharpMaskDialog() {
  const s = useSticky()
  const [amount, setAmount] = s(100)
  const [text, setText] = s('1.0')
  const [threshold, setThreshold] = s(0)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'unsharp_mask', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 1), amount: amount / 100, threshold }
  const ok = useFilterPreview(filter, preview)
  return (
    <DialogFrame title="Unsharp Mask" body="dialog-body column adjust" buttons={{ ok, preview: { checked: preview, onChange: setPreview } }}>
      <Field label="Amount:">
        <Slider value={amount} min={1} max={500} format={(v) => `${v}%`} onChange={setAmount} width={220} />
      </Field>
      <RadiusField text={text} onText={setText} fallback={1} />
      <Field label="Threshold:">
        <Slider value={threshold} min={0} max={255} format={(v) => `${v} levels`} onChange={setThreshold} width={220} />
      </Field>
    </DialogFrame>
  )
}

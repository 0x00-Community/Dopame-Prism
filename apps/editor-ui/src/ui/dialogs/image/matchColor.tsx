import * as actions from '../../../actions/index.ts'
import { op, type EditOp } from '../../../model/ops.ts'
import { useSticky } from '../../hooks/sticky.ts'
import { useWorkerOpPreview } from '../../hooks/workerPreview.ts'
import { useDoc } from '../../../state/store.ts'
import { Check, Dropdown, Field } from '../../widgets/widgets.tsx'
import { SliderField } from '../../widgets/sliderField.tsx'
import { DialogFrame, close } from '../frame.tsx'

export function MatchColorDialog() {
  const doc = useDoc()
  const s = useSticky()
  const [luminance, setLuminance] = s(100)
  const [intensity, setIntensity] = s(100)
  const [fade, setFade] = s(0)
  const [neutralize, setNeutralize] = s(false)
  const [preview, setPreview] = s(true)
  const target = doc?.activeLayerId ?? ''
  const sources = (doc?.layers ?? []).filter((n) => n.id !== target && n.kind !== 'group' && n.kind !== 'adjustment')
  const [source, setSource] = s(sources[0]?.id ?? '')
  const sourceId = sources.some((n) => n.id === source) ? source : (sources[0]?.id ?? '')
  const edit: EditOp | null = sourceId ? op('adjust.match_color', target, { source_id: sourceId, luminance, intensity, fade, neutralize }) : null
  const settle = useWorkerOpPreview('Match Color', edit, preview)
  const ok = () => {
    settle()
    if (edit) void actions.finishWorkerOp('Match Color', edit)
    else void actions.previewWorkerOp('Match Color', null)
    close()
  }
  const row = (label: string, value: number, min: number, max: number, set: (v: number) => void) => (
    <SliderField label={label} value={value} min={min} max={max} onChange={set} width={200} />
  )
  return (
    <DialogFrame title="Match Color" body="dialog-body column adjust" buttons={{ ok: { run: ok, disabled: !edit }, preview: { checked: preview, onChange: setPreview } }}>
      <span className="dialog-section">Destination Image</span>
      <span className="muted">Target: {doc?.layers.find((n) => n.id === target)?.name ?? '—'}</span>
      <span className="dialog-section">Image Options</span>
      {row('Luminance:', luminance, 1, 200, setLuminance)}
      {row('Color Intensity:', intensity, 1, 200, setIntensity)}
      {row('Fade:', fade, 0, 100, setFade)}
      <Check label="Neutralize" checked={neutralize} onChange={setNeutralize} />
      <span className="dialog-section">Image Statistics</span>
      <Field label="Layer:">
        <Dropdown<string> value={sourceId} options={sources.map((n) => ({ id: n.id, label: n.name }))} width={200} onChange={setSource} />
      </Field>
      {sources.length === 0 ? <span className="muted">Add another layer to use as the source.</span> : null}
    </DialogFrame>
  )
}

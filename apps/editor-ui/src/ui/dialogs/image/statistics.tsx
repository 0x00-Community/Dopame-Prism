import * as actions from '../../../actions/index.ts'
import { useDoc } from '../../../state/store.ts'
import { Dropdown, Field } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

type Mode = 'mean' | 'median' | 'minimum' | 'maximum' | 'range' | 'sum' | 'std_dev' | 'variance' | 'entropy' | 'skewness'

const MODES: readonly { id: Mode; label: string; group: number }[] = [
  { id: 'entropy', label: 'Entropy', group: 0 },
  { id: 'maximum', label: 'Maximum', group: 0 },
  { id: 'mean', label: 'Mean', group: 0 },
  { id: 'median', label: 'Median', group: 0 },
  { id: 'minimum', label: 'Minimum', group: 0 },
  { id: 'range', label: 'Range', group: 0 },
  { id: 'skewness', label: 'Skewness', group: 0 },
  { id: 'std_dev', label: 'Standard Deviation', group: 0 },
  { id: 'sum', label: 'Summation', group: 0 },
  { id: 'variance', label: 'Variance', group: 0 },
]

let remembered: Mode = 'median'

export function StatisticsDialog() {
  const doc = useDoc()
  const keep = useDialogValues()
  const [mode, setMode] = keep<Mode>(remembered)
  const ids = doc?.selectedTop.filter((id) => {
    const n = doc.layers.find((l) => l.id === id)
    return !!n && n.kind !== 'group' && n.kind !== 'adjustment'
  }) ?? []
  const ok = () => {
    remembered = mode
    close()
    actions.stackStatistics(ids, mode, MODES.find((m) => m.id === mode)!.label)
  }
  return (
    <DialogFrame title="Image Statistics" body="dialog-body column adjust" buttons={{ ok: { run: ok, disabled: ids.length < 2 } }}>
      <Field label="Stack Mode:">
        <Dropdown<Mode> value={mode} options={MODES} width={180} onChange={setMode} />
      </Field>
      <Field label="Use:">
        <span className="field-static">Selected Layers ({ids.length})</span>
      </Field>
      <span className="muted">Each pixel of the new layer is the chosen statistic of the selected layers at that pixel (Median removes things that appear in only a few shots).</span>
    </DialogFrame>
  )
}

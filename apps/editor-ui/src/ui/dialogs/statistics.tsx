import { useState } from 'react'
import { guarded } from '../../actions/internal.ts'
import { op } from '../../model/ops.ts'
import { store, useDoc } from '../../state/store.ts'
import { Dropdown, Field } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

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
  const [mode, setMode] = useState<Mode>(remembered)
  const ids = doc?.selectedTop.filter((id) => {
    const n = doc.layers.find((l) => l.id === id)
    return !!n && n.kind !== 'group' && n.kind !== 'adjustment'
  }) ?? []
  const ok = () => {
    remembered = mode
    close()
    const d = store.doc
    if (!d || ids.length < 2) return
    const label = MODES.find((m) => m.id === mode)!.label
    void guarded(() => d.commit(`Statistics: ${label}`, [op('layers.stack', '', { ids, mode, name: label })]))
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Image Statistics</div>
        <div className="dialog-body column adjust">
          <Field label="Stack Mode:">
            <Dropdown<Mode> value={mode} options={MODES} width={180} onChange={setMode} />
          </Field>
          <Field label="Use:">
            <span className="field-static">Selected Layers ({ids.length})</span>
          </Field>
          <span className="muted">Each pixel of the new layer is the chosen statistic of the selected layers at that pixel (Median removes things that appear in only a few shots).</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={ids.length < 2} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

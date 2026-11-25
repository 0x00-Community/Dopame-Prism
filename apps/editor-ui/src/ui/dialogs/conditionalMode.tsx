import { useState } from 'react'
import { conditionalModeChange, type ColorModeName } from '../../actions/image.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

const MODES: readonly { id: ColorModeName; label: string }[] = [
  { id: 'bitmap', label: 'Bitmap' },
  { id: 'gray', label: 'Grayscale' },
  { id: 'duotone', label: 'Duotone' },
  { id: 'indexed', label: 'Indexed Color' },
  { id: 'rgb', label: 'RGB Color' },
]

export function ConditionalModeDialog() {
  const doc = useDoc()
  const [sources, setSources] = useState<ColorModeName[]>(['bitmap', 'gray', 'duotone', 'indexed'])
  const [target, setTarget] = useState<'rgb' | 'gray'>('rgb')
  const current = doc?.snapshot.color_mode ?? 'rgb'
  const run = () => {
    close()
    void conditionalModeChange(sources, target)
  }
  useEnter(run)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Conditional Mode Change</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Source Mode</span>
          {MODES.map((m) => (
            <Check key={m.id} label={m.label} checked={sources.includes(m.id)} onChange={(on) => setSources((v) => (on ? [...v, m.id] : v.filter((x) => x !== m.id)))} />
          ))}
          <div className="variables-nav">
            <button onPointerUp={() => setSources(MODES.map((m) => m.id))}>All</button>
            <button onPointerUp={() => setSources([])}>None</button>
          </div>
          <span className="dialog-section">Target Mode</span>
          <Field label="Mode:">
            <Dropdown<'rgb' | 'gray'>
              value={target}
              options={[
                { id: 'rgb', label: 'RGB Color' },
                { id: 'gray', label: 'Grayscale' },
              ]}
              width={150}
              onChange={setTarget}
            />
          </Field>
          <span className="muted">The document is {MODES.find((m) => m.id === current)?.label ?? current}; it is converted only when that mode is ticked.</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={run}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

import { useEffect, useRef } from 'react'
import * as actions from '../../actions/index.ts'
import { op, type EditOp } from '../../model/ops.ts'
import { useSticky } from '../hooks/sticky.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

type Output = 'replace' | 'add' | 'subtract' | 'intersect'

const OUTPUTS: readonly { id: Output; label: string }[] = [
  { id: 'replace', label: 'New Selection' },
  { id: 'add', label: 'Add to Selection' },
  { id: 'subtract', label: 'Subtract from Selection' },
  { id: 'intersect', label: 'Intersect with Selection' },
]

export function FocusAreaDialog() {
  const doc = useDoc()
  const s = useSticky()
  const [range, setRange] = s(50)
  const [autoRange, setAutoRange] = s(true)
  const [noise, setNoise] = s(0)
  const [soften, setSoften] = s(true)
  const [output, setOutput] = s<Output>('replace')
  const [preview, setPreview] = s(true)
  const edit: EditOp | null = doc
    ? op('selection.focus_area', '', { ...(autoRange ? {} : { range }), ...(noise > 0 ? { noise } : {}), soften, mode: output })
    : null
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewWorkerOp('Focus Area', preview ? edit : null), 250)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [JSON.stringify(edit), preview])
  useEffect(
    () => () => {
      if (!done.current) void actions.previewWorkerOp('Focus Area', null)
    },
    [],
  )
  const ok = () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
    if (edit) void actions.finishWorkerOp('Focus Area', edit)
    close()
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Focus Area</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Parameters</span>
          <Field label="In-Focus Range:">
            <Slider
              value={range}
              min={0}
              max={100}
              format={(v) => (autoRange ? 'Auto' : `${v}`)}
              onChange={(v) => (setRange(v), setAutoRange(false))}
              width={200}
            />
          </Field>
          <Check label="Auto" checked={autoRange} onChange={setAutoRange} />
          <span className="dialog-section">Advanced</span>
          <Field label="Noise Level:">
            <Slider value={noise} min={0} max={100} format={(v) => `${v}`} onChange={setNoise} width={200} />
          </Field>
          <span className="dialog-section">Output</span>
          <Check label="Soften Edge" checked={soften} onChange={setSoften} />
          <Field label="Output To:">
            <Dropdown<Output> value={output} options={OUTPUTS} width={200} onChange={setOutput} />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!edit} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

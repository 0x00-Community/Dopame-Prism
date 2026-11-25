import { useEffect, useRef } from 'react'
import * as actions from '../../actions/index.ts'
import { op, type EditOp } from '../../model/ops.ts'
import { useSticky } from '../hooks/sticky.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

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
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewWorkerOp('Match Color', preview ? edit : null), 250)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [JSON.stringify(edit), preview])
  useEffect(
    () => () => {
      if (!done.current) void actions.previewWorkerOp('Match Color', null)
    },
    [],
  )
  const ok = () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
    if (edit) void actions.finishWorkerOp('Match Color', edit)
    else void actions.previewWorkerOp('Match Color', null)
    close()
  }
  useEnter(ok)
  useCancel(close)
  const row = (label: string, value: number, min: number, max: number, set: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}`} onChange={set} width={200} />
    </Field>
  )
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Match Color</div>
        <div className="dialog-body column adjust">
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

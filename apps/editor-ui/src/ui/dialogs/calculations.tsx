import { useEffect, useRef } from 'react'
import * as actions from '../../actions/index.ts'
import { op, type ChannelSourceWire, type EditOp } from '../../model/ops.ts'
import { useSticky } from '../hooks/sticky.ts'
import { store, useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field } from '../widgets/widgets.tsx'
import { BlendFields, blendArgs, ChannelSourceFields, DEFAULT_BLEND, normalizeSource, type BlendState } from './channelSource.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

type Result = 'channel' | 'selection'

export function CalculationsDialog() {
  const doc = useDoc()
  const s = useSticky()
  const [raw1, setSource1] = s<ChannelSourceWire>({ source_id: 'merged', channel: 'gray', invert: false })
  const [raw2, setSource2] = s<ChannelSourceWire>({ source_id: 'merged', channel: 'gray', invert: false })
  const [blend, setBlend] = s<BlendState>(DEFAULT_BLEND)
  const [result, setResult] = s<Result>('channel')
  const [preview, setPreview] = s(true)
  const source1 = normalizeSource(doc, raw1, 'gray')
  const source2 = normalizeSource(doc, raw2, 'gray')
  const args = { source1, source2, ...blendArgs(doc, blend) }
  const shown: EditOp = op('image.calculations', '', { ...args, result: 'channel' })
  const edit: EditOp = op('image.calculations', '', { ...args, result })
  const before = useRef<{ ids: Set<string>; target: string | null } | null>(null)
  if (!before.current && doc) before.current = { ids: new Set(doc.channels.map((c) => c.id)), target: doc.channelTarget }
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  const showMade = () => {
    const made = store.doc?.channels.find((c) => !c.quick_mask && !before.current?.ids.has(c.id))
    store.doc?.setChannelTarget(made?.id ?? before.current?.target ?? null)
  }
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewWorkerOp('Calculations', preview ? shown : null).then(showMade), 250)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [JSON.stringify(shown), preview])
  useEffect(
    () => () => {
      if (!done.current) void actions.previewWorkerOp('Calculations', null).then(showMade)
    },
    [],
  )
  const ok = () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
    void actions.finishWorkerOp('Calculations', edit).then(showMade)
    close()
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Calculations</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Source 1</span>
          <ChannelSourceFields doc={doc} value={source1} first="gray" onChange={setSource1} />
          <span className="dialog-section">Source 2</span>
          <ChannelSourceFields doc={doc} value={source2} first="gray" onChange={setSource2} />
          <span className="dialog-section">Blending</span>
          <BlendFields doc={doc} value={blend} onChange={setBlend} />
          <Field label="Result:">
            <Dropdown<Result>
              value={result}
              options={[
                { id: 'channel', label: 'New Channel' },
                { id: 'selection', label: 'Selection' },
              ]}
              width={140}
              onChange={setResult}
            />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

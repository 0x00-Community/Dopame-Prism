import { useEffect, useRef } from 'react'
import * as actions from '../../actions/index.ts'
import { op, type ChannelSourceWire, type EditOp } from '../../model/ops.ts'
import { useSticky } from '../hooks/sticky.ts'
import { useDoc } from '../../state/store.ts'
import { Check } from '../widgets/widgets.tsx'
import { BlendFields, blendArgs, ChannelSourceFields, DEFAULT_BLEND, normalizeSource, type BlendState } from './channelSource.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function ApplyImageDialog() {
  const doc = useDoc()
  const s = useSticky()
  const [rawSource, setSource] = s<ChannelSourceWire>({ source_id: 'merged', channel: 'rgb', invert: false })
  const [blend, setBlend] = s<BlendState>(DEFAULT_BLEND)
  const [preview, setPreview] = s(true)
  const target = doc?.activeLayerId ?? ''
  const source = normalizeSource(doc, rawSource, 'rgb')
  const edit: EditOp = op('image.apply', target, { ...source, ...blendArgs(doc, blend) })
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewWorkerOp('Apply Image', preview ? edit : null), 250)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [JSON.stringify(edit), preview])
  useEffect(
    () => () => {
      if (!done.current) void actions.previewWorkerOp('Apply Image', null)
    },
    [],
  )
  const ok = () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
    void actions.finishWorkerOp('Apply Image', edit)
    close()
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Apply Image</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Source</span>
          <ChannelSourceFields doc={doc} value={source} first="rgb" onChange={setSource} />
          <span className="dialog-section">Target: {doc?.layers.find((n) => n.id === target)?.name ?? '—'}</span>
          <BlendFields doc={doc} value={blend} onChange={setBlend} />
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

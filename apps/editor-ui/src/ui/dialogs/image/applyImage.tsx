import * as actions from '../../../actions/index.ts'
import { op, type ChannelSourceWire, type EditOp } from '../../../model/ops.ts'
import { useSticky } from '../../hooks/sticky.ts'
import { useWorkerOpPreview } from '../../hooks/workerPreview.ts'
import { useDoc } from '../../../state/store.ts'
import { BlendFields, blendArgs, ChannelSourceFields, DEFAULT_BLEND, normalizeSource, type BlendState } from './channelSource.tsx'
import { DialogFrame, close } from '../frame.tsx'

export function ApplyImageDialog() {
  const doc = useDoc()
  const s = useSticky()
  const [rawSource, setSource] = s<ChannelSourceWire>({ source_id: 'merged', channel: 'rgb', invert: false })
  const [blend, setBlend] = s<BlendState>(DEFAULT_BLEND)
  const [preview, setPreview] = s(true)
  const target = doc?.activeLayerId ?? ''
  const source = normalizeSource(doc, rawSource, 'rgb')
  const edit: EditOp = op('image.apply', target, { ...source, ...blendArgs(doc, blend) })
  const settle = useWorkerOpPreview('Apply Image', edit, preview)
  const ok = () => {
    settle()
    void actions.finishWorkerOp('Apply Image', edit)
    close()
  }
  return (
    <DialogFrame title="Apply Image" body="dialog-body column adjust" buttons={{ ok, preview: { checked: preview, onChange: setPreview } }}>
      <span className="dialog-section">Source</span>
      <ChannelSourceFields doc={doc} value={source} first="rgb" onChange={setSource} />
      <span className="dialog-section">Target: {doc?.layers.find((n) => n.id === target)?.name ?? '—'}</span>
      <BlendFields doc={doc} value={blend} onChange={setBlend} />
    </DialogFrame>
  )
}

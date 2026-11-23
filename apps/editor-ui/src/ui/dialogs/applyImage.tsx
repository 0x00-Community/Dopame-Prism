import { useEffect, useRef } from 'react'
import * as actions from '../../core/actions.ts'
import { op, type EditOp } from '../../core/ops.ts'
import { useSticky } from '../../core/sticky.ts'
import { useDoc } from '../../core/store.ts'
import { BLEND_MODES, type BlendMode } from '../../core/types.ts'
import { Check, Dropdown, Field, Slider } from '../widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

type Channel = 'rgb' | 'red' | 'green' | 'blue'

export function ApplyImageDialog() {
  const doc = useDoc()
  const s = useSticky()
  const [source, setSource] = s('merged')
  const [channel, setChannel] = s<Channel>('rgb')
  const [invert, setInvert] = s(false)
  const [mode, setMode] = s<BlendMode>('multiply')
  const [opacity, setOpacity] = s(100)
  const [preview, setPreview] = s(true)
  const target = doc?.activeLayerId ?? ''
  const layers = (doc?.layers ?? []).filter((n) => n.kind !== 'group' && n.kind !== 'adjustment')
  const sourceId = source === 'merged' || layers.some((n) => n.id === source) ? source : 'merged'
  const edit: EditOp = op('image.apply', target, { source_id: sourceId, channel, invert, mode, opacity: opacity / 100 })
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
          <Field label="Layer:">
            <Dropdown<string>
              value={sourceId}
              options={[{ id: 'merged', label: 'Merged' }, ...layers.map((n) => ({ id: n.id, label: n.name }))]}
              width={200}
              onChange={setSource}
            />
          </Field>
          <Field label="Channel:">
            <Dropdown<Channel>
              value={channel}
              options={[
                { id: 'rgb', label: 'RGB' },
                { id: 'red', label: 'Red' },
                { id: 'green', label: 'Green' },
                { id: 'blue', label: 'Blue' },
              ]}
              width={120}
              onChange={setChannel}
            />
          </Field>
          <Check label="Invert" checked={invert} onChange={setInvert} />
          <span className="muted">Target: {doc?.layers.find((n) => n.id === target)?.name ?? '—'}</span>
          <Field label="Blending:">
            <Dropdown<BlendMode> value={mode} options={BLEND_MODES} width={150} onChange={setMode} />
          </Field>
          <Field label="Opacity:">
            <Slider value={opacity} min={0} max={100} format={(v) => `${v}%`} onChange={setOpacity} width={200} />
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

import { guarded } from '../../core/actions/internal.ts'
import { op } from '../../core/ops.ts'
import { store, useDoc } from '../../core/store.ts'
import { close, Radios, useCancel, useEnter } from './frame.tsx'

export function AutoAlignDialog() {
  const doc = useDoc()
  const ids = doc?.selectedTop ?? []
  const ok = () => {
    close()
    const d = store.doc
    if (!d || ids.length < 2) return
    void guarded(() => d.commit('Auto-Align Layers', [op('layers.auto_align', '', { ids })]))
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Auto-Align Layers</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Projection</span>
          <Radios<'reposition'> value="reposition" options={[{ id: 'reposition', label: 'Reposition' }]} onChange={() => undefined} />
          <span className="muted">Moves each of the {ids.length} selected layers so it lines up with the bottom one (phase correlation on the whole image).</span>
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

export function AutoBlendDialog() {
  const doc = useDoc()
  const ids = doc?.selectedTop ?? []
  const ok = () => {
    close()
    const d = store.doc
    if (!d || ids.length < 2) return
    void guarded(() => d.commit('Auto-Blend Layers', [op('layers.auto_blend', '', { ids })]))
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Auto-Blend Layers</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Blend Method</span>
          <Radios<'stack'> value="stack" options={[{ id: 'stack', label: 'Stack Images' }]} onChange={() => undefined} />
          <span className="muted">Gives each of the {ids.length} selected layers a layer mask that keeps its sharpest areas (focus stacking).</span>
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

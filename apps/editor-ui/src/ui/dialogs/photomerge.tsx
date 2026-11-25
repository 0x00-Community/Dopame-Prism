import { useState } from 'react'
import { photomerge } from '../../actions/photomerge.ts'
import { Check } from '../widgets/widgets.tsx'
import { close, Radios, useCancel, useEnter } from './frame.tsx'

export function PhotomergeDialog() {
  const [blend, setBlend] = useState(true)
  const run = () => {
    close()
    void photomerge(blend)
  }
  useEnter(run)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Photomerge</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Layout</span>
          <Radios<'reposition'> value="reposition" options={[{ id: 'reposition', label: 'Reposition' }]} onChange={() => undefined} />
          <span className="dialog-section">Source Files</span>
          <span className="muted">Choose two or more overlapping photos after Browse; they are aligned by moving only, the canvas grows to hold all of them, and each seam is blended with a layer mask.</span>
          <Check label="Blend Images Together" checked={blend} onChange={setBlend} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={run}>
            Browse…
          </button>
        </div>
      </div>
    </div>
  )
}

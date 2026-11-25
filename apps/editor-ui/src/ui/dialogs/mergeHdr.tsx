import { useState } from 'react'
import { mergeToHdr } from '../../actions/mergeHdr.ts'
import { Check } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function MergeHdrDialog() {
  const [align, setAlign] = useState(true)
  const [keep, setKeep] = useState(false)
  const run = () => {
    close()
    void mergeToHdr(align, keep)
  }
  useEnter(run)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Merge to HDR Pro</div>
        <div className="dialog-body column adjust">
          <span className="muted">Choose two or more exposures of the same scene after Browse. They are fused into one 8-bit image (exposure fusion: each pixel is weighted by contrast, saturation and how well exposed it is, blended through Laplacian pyramids so there are no halos).</span>
          <Check label="Attempt to Automatically Align Source Images" checked={align} onChange={setAlign} />
          <Check label="Keep the Source Exposures as Hidden Layers" checked={keep} onChange={setKeep} />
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

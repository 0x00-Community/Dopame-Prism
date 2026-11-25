import { useState } from 'react'
import { loadFilesIntoStack } from '../../actions/loadStack.ts'
import { Check } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function LoadStackDialog() {
  const [align, setAlign] = useState(false)
  const run = () => {
    close()
    void loadFilesIntoStack(align)
  }
  useEnter(run)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Load Layers</div>
        <div className="dialog-body column adjust">
          <span className="muted">Choose the source files after Browse. Each file becomes one layer, named after the file, in a new document as large as the largest image.</span>
          <Check label="Attempt to Automatically Align Source Images" checked={align} onChange={setAlign} />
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

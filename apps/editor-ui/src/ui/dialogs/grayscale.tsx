import * as actions from '../../actions/index.ts'
import { close, useEnter } from './frame.tsx'

export function GrayscaleDialog() {
  const discard = () => {
    close()
    actions.setColorMode('gray')
  }
  useEnter(discard)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Grayscale</div>
        <div className="dialog-body column">
          <p className="dialog-message">Discard color information?</p>
          <p className="muted dialog-message">Converting keeps every layer and replaces each color with its gray value (30 % red, 59 % green, 11 % blue).</p>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={discard}>
            Discard
          </button>
        </div>
      </div>
    </div>
  )
}

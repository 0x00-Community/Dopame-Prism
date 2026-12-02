import * as actions from '../../actions/index.ts'
import { store, useApp } from '../../state/store.ts'
import { Icon } from '../widgets/widgets.tsx'

export function StartScreen() {
  const gpuAdapter = useApp((s) => s.gpuAdapter)
  const gpuError = useApp((s) => s.gpuError)
  return (
    <div className="start-screen">
      <div className="start-card">
        <div className="start-title">Dopame Prism</div>
        <div className="start-sub">{gpuAdapter ? `WebGPU · ${gpuAdapter}` : gpuError ? `CPU display · ${gpuError}` : 'Starting…'}</div>
        <div className="start-actions">
          <button className="primary" onPointerUp={() => store.set({ dialog: 'new' })}>
            <Icon name="filePlus" size={15} /> New file
          </button>
          <button onPointerUp={() => void actions.openImage()}>
            <Icon name="folder" size={15} /> Open…
          </button>
        </div>
      </div>
    </div>
  )
}

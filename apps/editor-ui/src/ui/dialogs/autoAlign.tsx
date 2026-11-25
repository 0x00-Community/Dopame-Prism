import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useDoc } from '../../state/store.ts'
import { close, Radios, useCancel, useEnter } from './frame.tsx'

export function AutoAlignDialog() {
  const doc = useDoc()
  const ids = doc?.selectedTop ?? []
  const [mode, setMode] = useState<'reposition' | 'sequence'>('reposition')
  const ok = () => {
    close()
    actions.autoAlignLayers(ids, mode)
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Auto-Align Layers</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Projection</span>
          <Radios<'reposition' | 'sequence'>
            value={mode}
            options={[
              { id: 'reposition', label: 'Reposition' },
              { id: 'sequence', label: 'Reposition – Sequence (panoramas)' },
            ]}
            onChange={setMode}
          />
          <span className="muted">
            {mode === 'reposition'
              ? `Moves each of the ${ids.length} selected layers so it lines up with the bottom one (phase correlation on the whole image).`
              : `Lines each of the ${ids.length} selected layers up with the layer below it and adds up the moves, so frames whose ends do not overlap still join.`}
          </span>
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
  const [method, setMethod] = useState<'panorama' | 'stack'>('panorama')
  const ok = () => {
    close()
    actions.autoBlendLayers(ids, method)
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Auto-Blend Layers</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Blend Method</span>
          <Radios<'panorama' | 'stack'>
            value={method}
            options={[
              { id: 'panorama', label: 'Panorama' },
              { id: 'stack', label: 'Stack Images' },
            ]}
            onChange={setMethod}
          />
          <span className="muted">
            {method === 'panorama'
              ? `Gives each of the ${ids.length} selected layers above the bottom one a layer mask that fades it in across the middle of its overlap with the layer below.`
              : `Gives each of the ${ids.length} selected layers a layer mask that keeps its sharpest areas (focus stacking).`}
          </span>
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

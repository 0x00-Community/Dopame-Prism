import { useState } from 'react'
import * as actions from '../../core/actions.ts'
import { useDoc } from '../../core/store.ts'
import { Check, Field, NumberField } from '../widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

export function fitSize(w: number, h: number, maxW: number, maxH: number, enlarge: boolean): { width: number; height: number } {
  let k = Math.min(maxW / w, maxH / h)
  if (!enlarge) k = Math.min(k, 1)
  return { width: Math.max(1, Math.round(w * k)), height: Math.max(1, Math.round(h * k)) }
}

export function FitImageDialog() {
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const [maxW, setMaxW] = useState(w)
  const [maxH, setMaxH] = useState(h)
  const [enlarge, setEnlarge] = useState(false)
  const out = fitSize(w, h, maxW, maxH, enlarge)
  const ok = () => {
    close()
    if (out.width !== w || out.height !== h) actions.resizeImage(out.width, out.height, 'bicubic')
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Fit Image</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Constrain Within</span>
          <Field label="Width:">
            <NumberField label="Fit width" value={maxW} min={1} max={300000} width={80} onChange={setMaxW} />
            <span className="muted">pixels</span>
          </Field>
          <Field label="Height:">
            <NumberField label="Fit height" value={maxH} min={1} max={300000} width={80} onChange={setMaxH} />
            <span className="muted">pixels</span>
          </Field>
          <Check label="Don’t Enlarge" checked={!enlarge} onChange={(v) => setEnlarge(!v)} />
          <span className="muted">
            {w} × {h} px → {out.width} × {out.height} px (Bicubic)
          </span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

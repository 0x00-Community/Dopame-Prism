import { useState } from 'react'
import * as actions from '../../core/actions.ts'
import type { BitmapOptions } from '../../core/actions/image.ts'
import { topLevel } from '../../core/actions/internal.ts'
import { useDoc } from '../../core/store.ts'
import { Dropdown, Field, NumberField } from '../widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

type Method = BitmapOptions['method']
type Shape = NonNullable<BitmapOptions['shape']>

const METHODS: readonly { id: Method; label: string }[] = [
  { id: 'threshold', label: '50% Threshold' },
  { id: 'pattern', label: 'Pattern Dither' },
  { id: 'diffusion', label: 'Diffusion Dither' },
  { id: 'halftone', label: 'Halftone Screen' },
]

const SHAPES: readonly { id: Shape; label: string }[] = [
  { id: 'round', label: 'Round' },
  { id: 'ellipse', label: 'Ellipse' },
  { id: 'line', label: 'Line' },
  { id: 'square', label: 'Square' },
  { id: 'cross', label: 'Cross' },
  { id: 'diamond', label: 'Diamond' },
]

export function BitmapDialog() {
  const doc = useDoc()
  const [method, setMethod] = useState<Method>('diffusion')
  const [frequency, setFrequency] = useState(12)
  const [angle, setAngle] = useState(45)
  const [shape, setShape] = useState<Shape>('round')
  const layers = doc ? topLevel(doc) : []
  const flatten = layers.length !== 1 || layers[0]?.kind !== 'raster'
  const ok = () => {
    close()
    actions.setBitmap(method === 'halftone' ? { method, frequency, angle, shape } : { method })
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Bitmap</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Resolution</span>
          <Field label="Input:">
            <span className="field-static">72 Pixels/Inch</span>
          </Field>
          <span className="dialog-section">Method</span>
          <Field label="Use:">
            <Dropdown<Method> value={method} options={METHODS} width={180} onChange={setMethod} />
          </Field>
          {method === 'halftone' ? (
            <>
              <span className="dialog-section">Halftone Screen</span>
              <Field label="Frequency:">
                <NumberField label="Frequency" value={frequency} min={1} max={999} step={0.5} width={64} onChange={setFrequency} />
                <span className="muted">Lines/Inch</span>
              </Field>
              <Field label="Angle:">
                <NumberField label="Angle" value={angle} min={-180} max={180} width={64} onChange={setAngle} />
                <span className="muted">Degrees</span>
              </Field>
              <Field label="Shape:">
                <Dropdown<Shape> value={shape} options={SHAPES} width={140} onChange={setShape} />
              </Field>
            </>
          ) : null}
          {flatten ? <span className="muted">Bitmap images have a single layer: the image is flattened first.</span> : null}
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

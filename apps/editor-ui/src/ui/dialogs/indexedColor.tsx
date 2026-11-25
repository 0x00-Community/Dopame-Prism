import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useDoc } from '../../state/store.ts'
import { Dropdown, Field, NumberField } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

type Palette = 'exact' | 'perceptual' | 'selective' | 'adaptive' | 'uniform' | 'web'

const PALETTES: readonly { id: Palette; label: string; group: number }[] = [
  { id: 'exact', label: 'Exact', group: 0 },
  { id: 'perceptual', label: 'Local (Perceptual)', group: 1 },
  { id: 'selective', label: 'Local (Selective)', group: 1 },
  { id: 'adaptive', label: 'Local (Adaptive)', group: 1 },
  { id: 'uniform', label: 'Uniform', group: 2 },
  { id: 'web', label: 'Web', group: 2 },
]

export function IndexedColorDialog() {
  const [palette, setPalette] = useState<Palette>('selective')
  const [colors, setColors] = useState(256)
  const [dither, setDither] = useState<'none' | 'diffusion'>('diffusion')
  const fixed = palette === 'web' || palette === 'uniform'
  const ok = () => {
    close()
    actions.setIndexedColor(palette, colors, dither)
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Indexed Color</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Palette</span>
          <Field label="Palette:">
            <Dropdown<Palette> value={palette} options={PALETTES} width={180} onChange={setPalette} />
          </Field>
          <Field label="Colors:">
            {palette === 'web' ? <span className="field-static">216</span> : <NumberField label="Colors" value={colors} min={2} max={256} width={64} onChange={setColors} />}
          </Field>
          <span className="dialog-section">Options</span>
          <Field label="Dither:">
            <Dropdown<'none' | 'diffusion'>
              value={dither}
              options={[
                { id: 'none', label: 'None' },
                { id: 'diffusion', label: 'Diffusion' },
              ]}
              width={140}
              onChange={setDither}
            />
          </Field>
          <span className="muted">{fixed ? 'A fixed palette.' : 'Local palettes are built from the image’s own colors (median cut).'} Every layer is mapped to the palette; later edits snap to it.</span>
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

export function ColorTableDialog() {
  const doc = useDoc()
  const palette = doc?.snapshot.palette ?? []
  useEnter(() => store.set({ dialog: null }))
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Color Table</div>
        <div className="dialog-body">
          <div className="color-table" role="grid" aria-label="Color table">
            {palette.map((c, i) => (
              <span key={i} role="gridcell" className="color-table-cell" title={`${i}: ${c[0]}, ${c[1]}, ${c[2]}`} style={{ background: `rgb(${c[0]},${c[1]},${c[2]})` }} />
            ))}
          </div>
          <span className="muted">{palette.length} colors</span>
        </div>
        <div className="dialog-actions">
          <button className="primary" onPointerUp={close}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

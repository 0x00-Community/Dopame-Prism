import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import type { ExportFormat } from '../../model/types.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

type CopyFormat = ExportFormat | 'pdf'

const FORMATS: readonly { id: CopyFormat; label: string; note: string }[] = [
  { id: 'psd', label: 'Photoshop (*.PSD)', note: 'Layers, masks, styles, channels and paths are kept.' },
  { id: 'bmp', label: 'BMP (*.BMP)', note: '24-bit; the image is flattened over white.' },
  { id: 'gif', label: 'GIF (*.GIF)', note: '256 colours with dithering; transparency is kept.' },
  { id: 'jpeg', label: 'JPEG (*.JPG)', note: 'Flattened over white; no transparency.' },
  { id: 'pdf', label: 'Photoshop PDF (*.PDF)', note: 'One page at the document size (72 ppi = 1 pt per pixel), the flattened image embedded as JPEG.' },
  { id: 'png', label: 'PNG (*.PNG)', note: 'Flattened with transparency.' },
  { id: 'tiff', label: 'TIFF (*.TIF)', note: 'Flattened RGBA, uncompressed, with the colour profile.' },
]

export function SaveCopyDialog() {
  const doc = useDoc()
  const [format, setFormat] = useState<CopyFormat>('psd')
  const [quality, setQuality] = useState(90)
  const [embed, setEmbed] = useState(true)
  const info = FORMATS.find((f) => f.id === format)!
  const ok = () => {
    close()
    void actions.saveCopy(format, quality, embed)
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Save a Copy</div>
        <div className="dialog-body column adjust">
          <Field label="Format:">
            <Dropdown<CopyFormat> value={format} options={FORMATS.map((f) => ({ id: f.id, label: f.label }))} width={190} onChange={setFormat} />
          </Field>
          {format === 'jpeg' || format === 'pdf' ? (
            <Field label="Quality:">
              <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={150} />
            </Field>
          ) : null}
          {format !== 'psd' && format !== 'gif' && format !== 'bmp' && format !== 'pdf' ? <Check label="Embed Color Profile" checked={embed} onChange={setEmbed} /> : null}
          <span className="muted">
            {info.note} The open document ({doc?.snapshot.name ?? 'Untitled'}) stays as it is.
          </span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            Save
          </button>
        </div>
      </div>
    </div>
  )
}

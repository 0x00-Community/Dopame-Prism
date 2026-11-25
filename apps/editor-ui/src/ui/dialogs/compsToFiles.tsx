import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import type { ExportFormat } from '../../model/types.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

const FORMATS: readonly { id: ExportFormat; label: string }[] = [
  { id: 'psd', label: 'PSD' },
  { id: 'png', label: 'PNG-24' },
  { id: 'jpeg', label: 'JPEG' },
  { id: 'tiff', label: 'TIFF' },
  { id: 'bmp', label: 'BMP' },
  { id: 'gif', label: 'GIF' },
]

export function CompsToFilesDialog() {
  const doc = useDoc()
  const comps = doc?.snapshot.comps ?? []
  const [prefix, setPrefix] = useState(doc?.snapshot.name ?? 'Untitled')
  const [format, setFormat] = useState<ExportFormat>('png')
  const [quality, setQuality] = useState(90)
  const [embed, setEmbed] = useState(true)
  const run = () => {
    if (comps.length === 0) return
    close()
    void actions.layerCompsToFiles({ prefix, format, quality, embedProfile: embed })
  }
  useEnter(run)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog export-layers">
        <div className="dialog-title">Layer Comps to Files</div>
        <div className="dialog-body column adjust">
          <Field label="File Name Prefix:">
            <input
              className="dialog-input export-layers-prefix"
              aria-label="File Name Prefix"
              value={prefix}
              onChange={(e) => setPrefix(e.target.value)}
              onKeyDown={(e) => {
                if (e.key !== 'Enter' && e.key !== 'Escape') e.stopPropagation()
              }}
            />
          </Field>
          <Field label="File Type:">
            <Dropdown<ExportFormat> value={format} options={FORMATS} width={150} onChange={setFormat} />
          </Field>
          {format === 'jpeg' ? (
            <Field label="Quality:">
              <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={150} />
            </Field>
          ) : null}
          {format === 'png' || format === 'jpeg' || format === 'tiff' ? <Check label="Include ICC Profile" checked={embed} onChange={setEmbed} /> : null}
          <span className="muted">
            {comps.length === 0
              ? 'This document has no layer comps.'
              : `${comps.length} layer comp${comps.length === 1 ? '' : 's'} (${comps.map((c) => c.name).join(', ')}) will be written as ${prefix || 'Untitled'}_0000_<comp name> files into the folder you choose next. The document itself is not changed.`}
          </span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={comps.length === 0} onPointerUp={run}>
            Run…
          </button>
        </div>
      </div>
    </div>
  )
}

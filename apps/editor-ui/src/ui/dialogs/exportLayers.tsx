import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import type { LayerExportOptions } from '../../actions/index.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

type Format = LayerExportOptions['format']

const FORMATS: readonly { id: Format; label: string }[] = [
  { id: 'png', label: 'PNG-24' },
  { id: 'jpeg', label: 'JPEG' },
  { id: 'tiff', label: 'TIFF' },
  { id: 'bmp', label: 'BMP' },
  { id: 'gif', label: 'GIF' },
]

export function ExportLayersDialog() {
  const doc = useDoc()
  const [prefix, setPrefix] = useState(doc?.snapshot.name ?? 'Untitled')
  const [format, setFormat] = useState<Format>('png')
  const [quality, setQuality] = useState(90)
  const [visibleOnly, setVisibleOnly] = useState(false)
  const [trim, setTrim] = useState(false)
  const [embed, setEmbed] = useState(true)
  const count = doc ? actions.exportableLayers(doc.snapshot.nodes, visibleOnly).length : 0
  const run = () => {
    if (count === 0) return
    close()
    void actions.exportLayersToFiles({ prefix, format, quality, visibleOnly, trim, embedProfile: embed })
  }
  useEnter(run)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog export-layers">
        <div className="dialog-title">Export Layers to Files</div>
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
          <Check label="Visible Layers Only" checked={visibleOnly} onChange={setVisibleOnly} />
          <Field label="File Type:">
            <Dropdown<Format> value={format} options={FORMATS} width={150} onChange={setFormat} />
          </Field>
          {format === 'jpeg' ? (
            <Field label="Quality:">
              <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={150} />
            </Field>
          ) : null}
          {format === 'png' || format === 'jpeg' || format === 'tiff' ? <Check label="Include ICC Profile" checked={embed} onChange={setEmbed} /> : null}
          <Check label="Trim Layers" checked={trim} onChange={setTrim} />
          <span className="muted">
            {count === 0
              ? 'No layers to export.'
              : `${count} layer${count === 1 ? '' : 's'} will be written as ${prefix || 'Untitled'}_0000_<layer name> files into the folder you choose next. Empty layers are skipped when trimming.`}
          </span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={count === 0} onPointerUp={run}>
            Run…
          </button>
        </div>
      </div>
    </div>
  )
}

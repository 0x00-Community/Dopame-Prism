import * as actions from '../../../actions/index.ts'
import type { ExportFormat } from '../../../model/types.ts'
import { useDoc } from '../../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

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
  const keep = useDialogValues()
  const [prefix, setPrefix] = keep(doc?.snapshot.name ?? 'Untitled')
  const [format, setFormat] = keep<ExportFormat>('png')
  const [quality, setQuality] = keep(90)
  const [embed, setEmbed] = keep(true)
  const run = () => {
    if (comps.length === 0) return
    close()
    void actions.layerCompsToFiles({ prefix, format, quality, embedProfile: embed })
  }
  return (
    <DialogFrame title="Layer Comps to Files" className="export-layers" body="dialog-body column adjust" buttons={{ ok: { label: 'Run…', run, disabled: comps.length === 0 } }}>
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
    </DialogFrame>
  )
}

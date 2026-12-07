import * as actions from '../../../actions/index.ts'
import { exportSvg } from '../../../actions/index.ts'
import { bitDepth } from '../../../model/colorProfile.ts'
import { exportOutcome, exportWidthLimit, outcomeText, scaleFits } from '../../../model/exportOutcome.ts'
import { useDoc } from '../../../state/store.ts'
import { Check, Dropdown, Field, ImageCanvas, NumberField, Slider } from '../../widgets/widgets.tsx'
import { useCompositeThumb } from '../filters/render.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

const SCALES = [25, 33, 50, 66, 75, 100, 150, 200, 300]

export function ExportAsDialog() {
  const doc = useDoc()
  const thumb = useCompositeThumb()
  const dw = doc?.snapshot.width ?? 1
  const dh = doc?.snapshot.height ?? 1
  const keep = useDialogValues()
  const [format, setFormat] = keep<'png' | 'jpeg' | 'gif' | 'svg' | 'pdf'>('png')
  const [quality, setQuality] = keep(90)
  const [transparency, setTransparency] = keep(true)
  const [chosen, setWidth] = keep(dw)
  const limit = exportWidthLimit(dw, dh)
  const width = Math.min(chosen, limit)
  const scales = SCALES.filter((s) => scaleFits(dw, dh, s))
  const [convertSrgb, setConvertSrgb] = keep(true)
  const [embedProfile, setEmbedProfile] = keep(true)
  const height = Math.max(1, Math.round((width * dh) / dw))
  const scale = Math.round((width / dw) * 1000) / 10
  const vector = format === 'svg' || format === 'pdf'
  const outcome = exportOutcome({
    format,
    depth: bitDepth(doc?.snapshot.color),
    profile: doc?.snapshot.color?.profile,
    convertSrgb: vector || convertSrgb,
    embedProfile: format === 'pdf' || (format !== 'svg' && embedProfile),
  })
  const ok = () => {
    close()
    if (format === 'svg') void exportSvg({ width, height })
    else if (format === 'pdf') void actions.exportPdf(quality, width, height)
    else void actions.exportWithOptions({ format, quality, width, height, transparency, convertSrgb, embedProfile })
  }
  return (
    <DialogFrame title="Export As" className="export-as" body="export-as-body" buttons={{ ok: { label: 'Export', run: ok } }}>
      <div className="export-as-preview">
        {thumb ? <ImageCanvas width={thumb.w} height={thumb.h} data={thumb.data} className={format === 'jpeg' || !transparency ? 'export-flat' : 'export-alpha'} /> : null}
        <div className="muted export-as-line">
          {width} × {height} px · {format === 'png' ? 'PNG' : format === 'gif' ? 'GIF (256 colors)' : format === 'svg' ? 'SVG (vectors kept)' : format === 'pdf' ? `PDF, JPEG ${quality}%` : `JPG ${quality}%`}
        </div>
        <div className={`muted export-as-line export-outcome${outcome.narrowed ? ' export-narrowed' : ''}`} data-testid="export-outcome">
          {outcomeText(outcome)}
        </div>
      </div>
      <div className="dialog-body column adjust export-as-settings">
        <span className="dialog-section">File Settings</span>
        <Field label="Format:">
          <Dropdown<'png' | 'jpeg' | 'gif' | 'svg' | 'pdf'>
            value={format}
            options={[
              { id: 'png', label: 'PNG' },
              { id: 'jpeg', label: 'JPG' },
              { id: 'gif', label: 'GIF' },
              { id: 'svg', label: 'SVG' },
              { id: 'pdf', label: 'PDF' },
            ]}
            width={110}
            onChange={setFormat}
          />
        </Field>
        {format === 'png' || format === 'gif' ? <Check label="Transparency" checked={transparency} onChange={setTransparency} /> : null}
        {format === 'jpeg' || format === 'pdf' ? (
          <Field label="Quality:">
            <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={150} />
          </Field>
        ) : null}
        <span className="dialog-section">Image Size</span>
        <Field label="Width:">
          <NumberField label="Export width" value={width} min={1} max={limit} width={72} onChange={(v) => setWidth(Math.round(v))} />
          <span className="muted">px</span>
        </Field>
        <Field label="Height:">
          <span className="field-static">{height} px</span>
        </Field>
        <Field label="Scale:">
          <Dropdown<string>
            value={scales.includes(scale) ? String(scale) : 'custom'}
            options={[...scales.map((s) => ({ id: String(s), label: `${s}%` })), ...(scales.includes(scale) ? [] : [{ id: 'custom', label: `${scale}%` }])]}
            width={90}
            onChange={(id) => id !== 'custom' && setWidth(Math.max(1, Math.round((dw * Number(id)) / 100)))}
          />
        </Field>
        {format === 'svg' || format === 'pdf' ? (
          <span className="muted">{format === 'svg' ? 'Shape, custom shape and type layers stay vectors; other layers are embedded as sRGB PNG images.' : 'One page at this size, the image embedded as JPEG tagged sRGB.'}</span>
        ) : (
          <>
            <span className="dialog-section">Color Space</span>
            <Check label="Convert to sRGB" checked={convertSrgb} onChange={setConvertSrgb} />
            <Check label="Embed Color Profile" checked={embedProfile} onChange={setEmbedProfile} />
          </>
        )}
      </div>
    </DialogFrame>
  )
}

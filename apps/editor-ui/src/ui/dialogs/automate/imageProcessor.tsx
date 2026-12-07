import * as actions from '../../../actions/index.ts'
import type { ProcessorTarget } from '../../../actions/index.ts'
import { useApp } from '../../../state/store.ts'
import { Check, Field, NumberField, Slider } from '../../widgets/widgets.tsx'
import { DialogFrame, OutcomeLine, close, Radios } from '../frame.tsx'
import { bitDepth } from '../../../model/colorProfile.ts'
import { bulkOutcome } from '../../../model/exportOutcome.ts'
import { useDialogValues } from '../../hooks/sticky.ts'

type Source = 'open' | 'files'

function TargetRow({ title, value, onChange, children }: { title: string; value: ProcessorTarget; onChange: (v: ProcessorTarget) => void; children?: React.ReactNode }) {
  const set = (patch: Partial<ProcessorTarget>) => onChange({ ...value, ...patch })
  return (
    <div className="processor-target">
      <div className="processor-row">
        <Check label={title} checked={value.enabled} onChange={(enabled) => set({ enabled })} />
        <Check label="Resize to Fit" checked={value.resize} disabled={!value.enabled} onChange={(resize) => set({ resize })} />
      </div>
      {value.enabled ? (
        <div className="processor-row indent">
          <span className="muted">W:</span>
          <NumberField label={`${title} width`} value={value.width} min={1} max={300000} width={70} disabled={!value.resize} onChange={(width) => set({ width })} />
          <span className="muted">H:</span>
          <NumberField label={`${title} height`} value={value.height} min={1} max={300000} width={70} disabled={!value.resize} onChange={(height) => set({ height })} />
          <span className="muted">px</span>
        </div>
      ) : null}
      {value.enabled ? children : null}
    </div>
  )
}

export function ImageProcessorDialog() {
  const open = useApp((s) => s.docs.length)
  const deep = useApp((s) => s.docs.filter((d) => bitDepth(d.snapshot.color) === 16).length)
  const keep = useDialogValues()
  const [source, setSource] = keep<Source>(open > 0 ? 'open' : 'files')
  const [jpeg, setJpeg] = keep<ProcessorTarget>({ enabled: true, resize: false, width: 1600, height: 1600 })
  const [quality, setQuality] = keep(80)
  const [toSrgb, setToSrgb] = keep(true)
  const [psd, setPsd] = keep<ProcessorTarget>({ enabled: false, resize: false, width: 1600, height: 1600 })
  const [tiff, setTiff] = keep<ProcessorTarget>({ enabled: false, resize: false, width: 1600, height: 1600 })
  const [icc, setIcc] = keep(true)
  const [copyright, setCopyright] = keep('')
  const jpegOutcome = bulkOutcome('jpeg', source === 'open' ? [...Array<number>(deep).fill(16), ...Array<number>(open - deep).fill(8)] : null)
  const any = jpeg.enabled || psd.enabled || tiff.enabled
  const run = () => {
    if (!any) return
    close()
    void actions.runImageProcessor({ source, jpeg: { ...jpeg, quality, toSrgb }, psd, tiff, icc, copyright })
  }
  return (
    <DialogFrame title="Image Processor" className="image-processor" buttons={{ ok: { label: 'Run…', run, disabled: !any } }}>
      <span className="dialog-section">1 · Select the images to process</span>
      <Radios<Source>
        value={source}
        options={[
          { id: 'open', label: `Use Open Images (${open})`, disabled: open === 0 },
          { id: 'files', label: 'Select Files…' },
        ]}
        onChange={setSource}
      />
      <span className="dialog-section">2 · Select location to save processed images</span>
      <span className="muted">You choose a folder after Run; each file type goes into its own JPEG, PSD or TIFF subfolder.</span>
      <span className="dialog-section">3 · File Type</span>
      <TargetRow title="Save as JPEG" value={jpeg} onChange={setJpeg}>
        <div className="processor-row indent">
          <span className="muted">Quality:</span>
          <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={130} />
          <Check label="Convert Profile to sRGB" checked={toSrgb} onChange={setToSrgb} />
        </div>
        <OutcomeLine text={`${jpegOutcome.text}.`} narrowed={jpegOutcome.narrowed} />
      </TargetRow>
      <TargetRow title="Save as PSD" value={psd} onChange={setPsd} />
      <TargetRow title="Save as TIFF" value={tiff} onChange={setTiff} />
      {psd.enabled || tiff.enabled ? <span className="muted">PSD and TIFF keep 16 bits per channel when the image has them.</span> : null}
      <span className="dialog-section">4 · Preferences</span>
      <Field label="Copyright Info:">
        <input
          className="dialog-input processor-copyright"
          aria-label="Copyright Info"
          value={copyright}
          onChange={(e) => setCopyright(e.target.value)}
          onKeyDown={(e) => e.stopPropagation()}
        />
      </Field>
      <Check label="Include ICC Profile" checked={icc} onChange={setIcc} />
    </DialogFrame>
  )
}

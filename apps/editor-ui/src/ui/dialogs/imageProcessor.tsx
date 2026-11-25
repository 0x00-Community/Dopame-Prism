import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import type { ProcessorTarget } from '../../actions/index.ts'
import { useApp } from '../../state/store.ts'
import { Check, Field, NumberField, Slider } from '../widgets/widgets.tsx'
import { close, Radios, useCancel } from './frame.tsx'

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
  const [source, setSource] = useState<Source>(open > 0 ? 'open' : 'files')
  const [jpeg, setJpeg] = useState<ProcessorTarget>({ enabled: true, resize: false, width: 1600, height: 1600 })
  const [quality, setQuality] = useState(80)
  const [toSrgb, setToSrgb] = useState(true)
  const [psd, setPsd] = useState<ProcessorTarget>({ enabled: false, resize: false, width: 1600, height: 1600 })
  const [tiff, setTiff] = useState<ProcessorTarget>({ enabled: false, resize: false, width: 1600, height: 1600 })
  const [icc, setIcc] = useState(true)
  const [copyright, setCopyright] = useState('')
  const any = jpeg.enabled || psd.enabled || tiff.enabled
  const run = () => {
    if (!any) return
    close()
    void actions.runImageProcessor({ source, jpeg: { ...jpeg, quality, toSrgb }, psd, tiff, icc, copyright })
  }
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog image-processor">
        <div className="dialog-title">Image Processor</div>
        <div className="dialog-body column">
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
          </TargetRow>
          <TargetRow title="Save as PSD" value={psd} onChange={setPsd} />
          <TargetRow title="Save as TIFF" value={tiff} onChange={setTiff} />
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
        </div>
        <div className="dialog-actions">
          <button className="primary" disabled={!any} onPointerUp={run}>
            Run…
          </button>
          <button onPointerUp={close}>Cancel</button>
        </div>
      </div>
    </div>
  )
}

import { useState } from 'react'
import * as actions from '../../core/actions.ts'
import { useDoc } from '../../core/store.ts'
import { Check, Dropdown, Field, ImageCanvas, NumberField, Slider } from '../widgets.tsx'
import { useCompositeThumb } from './filters/render.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

const SCALES = [25, 33, 50, 66, 75, 100, 150, 200, 300]

export function ExportAsDialog() {
  const doc = useDoc()
  const thumb = useCompositeThumb()
  const dw = doc?.snapshot.width ?? 1
  const dh = doc?.snapshot.height ?? 1
  const [format, setFormat] = useState<'png' | 'jpeg' | 'gif'>('png')
  const [quality, setQuality] = useState(90)
  const [transparency, setTransparency] = useState(true)
  const [width, setWidth] = useState(dw)
  const [convertSrgb, setConvertSrgb] = useState(true)
  const [embedProfile, setEmbedProfile] = useState(true)
  const height = Math.max(1, Math.round((width * dh) / dw))
  const scale = Math.round((width / dw) * 1000) / 10
  const ok = () => {
    close()
    void actions.exportWithOptions({ format, quality, width, height, transparency, convertSrgb, embedProfile })
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog export-as">
        <div className="dialog-title">Export As</div>
        <div className="export-as-body">
          <div className="export-as-preview">
            {thumb ? <ImageCanvas width={thumb.w} height={thumb.h} data={thumb.data} className={format === 'jpeg' || !transparency ? 'export-flat' : 'export-alpha'} /> : null}
            <span className="muted">
              {width} × {height} px · {format === 'png' ? 'PNG' : format === 'gif' ? 'GIF (256 colors)' : `JPG ${quality}%`}
            </span>
          </div>
          <div className="dialog-body column adjust export-as-settings">
            <span className="dialog-section">File Settings</span>
            <Field label="Format:">
              <Dropdown<'png' | 'jpeg' | 'gif'>
                value={format}
                options={[
                  { id: 'png', label: 'PNG' },
                  { id: 'jpeg', label: 'JPG' },
                  { id: 'gif', label: 'GIF' },
                ]}
                width={110}
                onChange={setFormat}
              />
            </Field>
            {format !== 'jpeg' ? <Check label="Transparency" checked={transparency} onChange={setTransparency} /> : null}
            {format === 'jpeg' ? (
              <Field label="Quality:">
                <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={150} />
              </Field>
            ) : null}
            <span className="dialog-section">Image Size</span>
            <Field label="Width:">
              <NumberField label="Export width" value={width} min={1} max={16384} width={72} onChange={(v) => setWidth(Math.round(v))} />
              <span className="muted">px</span>
            </Field>
            <Field label="Height:">
              <span className="field-static">{height} px</span>
            </Field>
            <Field label="Scale:">
              <Dropdown<string>
                value={SCALES.includes(scale) ? String(scale) : 'custom'}
                options={[...SCALES.map((s) => ({ id: String(s), label: `${s}%` })), ...(SCALES.includes(scale) ? [] : [{ id: 'custom', label: `${scale}%` }])]}
                width={90}
                onChange={(id) => id !== 'custom' && setWidth(Math.max(1, Math.round((dw * Number(id)) / 100)))}
              />
            </Field>
            <span className="dialog-section">Color Space</span>
            <Check label="Convert to sRGB" checked={convertSrgb} onChange={setConvertSrgb} />
            <Check label="Embed Color Profile" checked={embedProfile} onChange={setEmbedProfile} />
          </div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            Export
          </button>
        </div>
      </div>
    </div>
  )
}

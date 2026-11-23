import { useEffect, useRef, useState } from 'react'
import * as actions from '../../core/actions.ts'
import { store, useApp, useDoc } from '../../core/store.ts'
import type { Adjustment } from '../../core/types.ts'
import type { SelectionMode } from '../../core/store.ts'
import { Check, Dropdown, Field, Slider } from '../widgets.tsx'
import { useEnter, useCancel, close, Radios } from './frame.tsx'
import { useAdjustPreview } from './adjust.tsx'
import { digits } from './image.tsx'

export function FeatherDialog() {
  const [radius, setRadius] = useState(5)
  const valid = radius > 0 && radius <= 250
  const ok = () => {
    if (!valid) return
    close()
    actions.featherSelection(radius)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">Feather Selection</div>
        <div className="dialog-body column">
          <div className="dialog-form">
            <Field label="Feather Radius:">
              <input value={String(radius)} onChange={(e) => setRadius(digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
            </Field>
            <span className="muted">pixels</span>
          </div>
          <Check label="Apply effect at canvas bounds" checked={false} disabled />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

const NEW_CHANNEL = '__new__'

export function SaveSelectionDialog() {
  const doc = useDoc()
  const channels = (doc?.channels ?? []).filter((c) => !c.quick_mask)
  const [channel, setChannel] = useState<string>(NEW_CHANNEL)
  const [name, setName] = useState('')
  const [mode, setMode] = useState<SelectionMode>('replace')
  const isNew = channel === NEW_CHANNEL
  const ok = () => {
    close()
    actions.saveSelection(isNew ? { name: name.trim() } : { channel, mode })
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Save Selection</div>
        <div className="dialog-body column">
          <div className="dialog-section">Destination</div>
          <div className="dialog-form column">
            <Field label="Document:">
              <Dropdown value="doc" options={[{ id: 'doc', label: doc?.snapshot.name ?? '' }]} onChange={() => {}} width={180} />
            </Field>
            <Field label="Channel:">
              <Dropdown
                value={channel}
                options={[{ id: NEW_CHANNEL, label: 'New', group: 0 }, ...channels.map((c) => ({ id: c.id, label: c.name, group: 1 }))]}
                onChange={(v) => {
                  setChannel(v)
                  setMode('replace')
                }}
                width={180}
              />
            </Field>
            <Field label="Name:">
              <input value={isNew ? name : ''} disabled={!isNew} onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
            </Field>
          </div>
          <div className="dialog-section">Operation</div>
          <Radios<SelectionMode>
            value={mode}
            onChange={setMode}
            options={[
              { id: 'replace', label: isNew ? 'New Channel' : 'Replace Channel' },
              { id: 'add', label: 'Add to Channel', disabled: isNew },
              { id: 'subtract', label: 'Subtract from Channel', disabled: isNew },
              { id: 'intersect', label: 'Intersect with Channel', disabled: isNew },
            ]}
          />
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

export function LoadSelectionDialog() {
  const doc = useDoc()
  const channels = (doc?.channels ?? []).filter((c) => !c.quick_mask)
  const [channel, setChannel] = useState<string>(channels[0]?.id ?? '')
  const [invert, setInvert] = useState(false)
  const [mode, setMode] = useState<SelectionMode>('replace')
  const hasSelection = !!doc?.selection
  const ok = () => {
    if (!channel) return
    close()
    actions.loadSelection(channel, mode, invert)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Load Selection</div>
        <div className="dialog-body column">
          <div className="dialog-section">Source</div>
          <div className="dialog-form column">
            <Field label="Document:">
              <Dropdown value="doc" options={[{ id: 'doc', label: doc?.snapshot.name ?? '' }]} onChange={() => {}} width={180} />
            </Field>
            <Field label="Channel:">
              <Dropdown value={channel} options={channels.map((c) => ({ id: c.id, label: c.name }))} onChange={setChannel} width={180} />
            </Field>
            <Check label="Invert" checked={invert} onChange={setInvert} />
          </div>
          <div className="dialog-section">Operation</div>
          <Radios<SelectionMode>
            value={mode}
            onChange={setMode}
            options={[
              { id: 'replace', label: 'New Selection' },
              { id: 'add', label: 'Add to Selection', disabled: !hasSelection },
              { id: 'subtract', label: 'Subtract from Selection', disabled: !hasSelection },
              { id: 'intersect', label: 'Intersect with Selection', disabled: !hasSelection },
            ]}
          />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!channel} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function ModifySelectionDialog() {
  const kind = useApp((s) => s.modifyKind)
  const spec = actions.MODIFY_LABELS[kind]
  const [radius, setRadius] = useState(kind === 'border' ? 10 : 5)
  const valid = radius >= 1 && radius <= spec.max
  const ok = () => {
    if (!valid) return
    close()
    actions.modifySelection(kind, radius)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">{spec.title}</div>
        <div className="dialog-body column">
          <div className="dialog-form">
            <Field label={spec.field}>
              <input value={String(radius)} onChange={(e) => setRadius(digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
            </Field>
            <span className="muted">pixels</span>
          </div>
          <Check label="Apply effect at canvas bounds" checked={false} disabled />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function StrokeSelectionDialog() {
  const fg = useApp((s) => s.fg)
  const [width, setWidth] = useState(1)
  const [location, setLocation] = useState<'inside' | 'center' | 'outside'>('center')
  const [opacity, setOpacity] = useState(100)
  const valid = width >= 1 && width <= 250
  const ok = () => {
    if (!valid) return
    close()
    actions.strokeSelection(width, fg, location, opacity / 100)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Stroke</div>
        <div className="dialog-body column">
          <div className="dialog-section">Stroke</div>
          <div className="dialog-form">
            <Field label="Width:">
              <input value={String(width)} onChange={(e) => setWidth(digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
            </Field>
            <span className="muted">px</span>
            <Field label="Color:">
              <span className="options-swatch" style={{ background: `rgb(${fg[0]},${fg[1]},${fg[2]})` }} title="The foreground color" />
            </Field>
          </div>
          <div className="dialog-section">Location</div>
          <Radios
            value={location}
            onChange={setLocation}
            options={[
              { id: 'inside', label: 'Inside' },
              { id: 'center', label: 'Center' },
              { id: 'outside', label: 'Outside' },
            ]}
          />
          <div className="dialog-section">Blending</div>
          <Field label="Opacity:">
            <Slider value={opacity} min={1} max={100} format={(v) => `${v}%`} onChange={setOpacity} width={180} />
          </Field>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function ColorRangeDialog() {
  const doc = useDoc()
  const samples = useApp((s) => s.colorSamples)
  const [kind, setKind] = useState<actions.ColorRangeKind>('sampled')
  const [fuzziness, setFuzziness] = useState(40)
  const [image, setImage] = useState<{ w: number; h: number; rgba: Uint8Array } | null>(null)
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    if (!doc) return
    let level = 0
    while (level < 4 && Math.max(doc.snapshot.width, doc.snapshot.height) >> level > 200) level++
    const w = Math.ceil(doc.snapshot.width / 2 ** level)
    const h = Math.ceil(doc.snapshot.height / 2 ** level)
    void doc.readComposite({ x: 0, y: 0, w, h }, level).then((rgba) => setImage({ w, h, rgba }))
  }, [doc])
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx || !image) return
    canvas.width = image.w
    canvas.height = image.h
    const out = ctx.createImageData(image.w, image.h)
    for (let i = 0; i < image.w * image.h; i++) {
      const p = i * 4
      const v = kind === 'sampled' && samples.length === 0 ? 0 : actions.colorRangeValue(kind, samples, fuzziness, image.rgba[p]!, image.rgba[p + 1]!, image.rgba[p + 2]!) * (image.rgba[p + 3]! / 255)
      out.data.set([v * 255, v * 255, v * 255, 255], p)
    }
    ctx.putImageData(out, 0, 0)
  })
  const ok = () => {
    close()
    actions.colorRange(kind, fuzziness, 'replace')
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop passthrough">
      <div className="dialog small floating">
        <div className="dialog-title">Color Range</div>
        <div className="dialog-body column">
          <Field label="Select:">
            <Dropdown<actions.ColorRangeKind>
              value={kind}
              options={[
                { id: 'sampled', label: 'Sampled Colors' },
                { id: 'highlights', label: 'Highlights' },
                { id: 'midtones', label: 'Midtones' },
                { id: 'shadows', label: 'Shadows' },
              ]}
              onChange={setKind}
              width={170}
            />
          </Field>
          <Field label="Fuzziness:">
            <Slider value={fuzziness} min={0} max={200} format={(v) => `${v}`} onChange={setFuzziness} width={170} />
          </Field>
          <div className="color-range-samples">
            {samples.length === 0 ? <span className="muted">Click the image to sample a color (Shift: add)</span> : null}
            {samples.map((c, i) => (
              <span key={i} className="options-swatch" style={{ background: `rgb(${c[0]},${c[1]},${c[2]})` }} />
            ))}
          </div>
          <canvas ref={ref} className="color-range-preview" />
          <span className="muted">Selection preview (white = selected)</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={kind === 'sampled' && samples.length === 0} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function ReplaceColorDialog() {
  const doc = useDoc()
  const samples = useApp((s) => s.colorSamples)
  const [fuzziness, setFuzziness] = useState(40)
  const [hue, setHue] = useState(0)
  const [saturation, setSaturation] = useState(0)
  const [lightness, setLightness] = useState(0)
  const [preview, setPreview] = useState(true)
  const [image, setImage] = useState<{ w: number; h: number; rgba: Uint8Array } | null>(null)
  const ref = useRef<HTMLCanvasElement>(null)
  const sample = samples[samples.length - 1] ?? null
  const adj: Adjustment = {
    kind: 'replace_color',
    params: { color_r: sample?.[0] ?? 0, color_g: sample?.[1] ?? 0, color_b: sample?.[2] ?? 0, fuzziness, hue, saturation, lightness },
  }
  useAdjustPreview(adj, preview && !!sample)
  useEffect(() => {
    if (!doc) return
    let level = 0
    while (level < 4 && Math.max(doc.snapshot.width, doc.snapshot.height) >> level > 200) level++
    const w = Math.ceil(doc.snapshot.width / 2 ** level)
    const h = Math.ceil(doc.snapshot.height / 2 ** level)
    void doc.readComposite({ x: 0, y: 0, w, h }, level).then((rgba) => setImage({ w, h, rgba }))
  }, [doc])
  useEffect(() => {
    const canvas = ref.current
    const ctx = canvas?.getContext('2d')
    if (!canvas || !ctx || !image) return
    canvas.width = image.w
    canvas.height = image.h
    const out = ctx.createImageData(image.w, image.h)
    for (let i = 0; i < image.w * image.h; i++) {
      const p = i * 4
      const v = sample ? actions.colorRangeValue('sampled', [sample], fuzziness, image.rgba[p]!, image.rgba[p + 1]!, image.rgba[p + 2]!) * (image.rgba[p + 3]! / 255) : 0
      out.data.set([v * 255, v * 255, v * 255, 255], p)
    }
    ctx.putImageData(out, 0, 0)
  })
  const ok = () => {
    if (!sample) return
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop passthrough">
      <div className="dialog small floating">
        <div className="dialog-title">Replace Color</div>
        <div className="dialog-body column">
          <span className="muted">Selection</span>
          <div className="color-range-samples">
            {sample ? <span className="options-swatch" title="Color" style={{ background: `rgb(${sample[0]},${sample[1]},${sample[2]})` }} /> : <span className="muted">Click the image to pick a color</span>}
          </div>
          <Field label="Fuzziness:">
            <Slider value={fuzziness} min={0} max={200} format={(v) => `${v}`} onChange={setFuzziness} width={170} />
          </Field>
          <canvas ref={ref} className="color-range-preview" />
          <span className="muted">Replacement</span>
          <Field label="Hue:">
            <Slider value={hue} min={-180} max={180} format={(v) => `${v}`} onChange={setHue} width={170} />
          </Field>
          <Field label="Saturation:">
            <Slider value={saturation} min={-100} max={100} format={(v) => `${v}`} onChange={setSaturation} width={170} />
          </Field>
          <Field label="Lightness:">
            <Slider value={lightness} min={-100} max={100} format={(v) => `${v}`} onChange={setLightness} width={170} />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!sample} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

const REFINE_VIEWS = [
  { id: '1', label: 'Overlay' },
  { id: '2', label: 'On Black' },
  { id: '3', label: 'On White' },
] as const

export function SelectAndMaskDialog() {
  const [view, setView] = useState<'1' | '2' | '3'>('1')
  const [radius, setRadius] = useState(0)
  const [smooth, setSmooth] = useState(0)
  const [feather, setFeather] = useState(0)
  const [contrast, setContrast] = useState(0)
  const [shift, setShift] = useState(0)
  const [output, setOutput] = useState<'selection' | 'layer_mask'>('selection')
  const settings = { radius, smooth, feather, contrast, shift }
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  useEffect(() => {
    store.set({ selectionView: Number(view) })
  }, [view])
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewRefine(settings), 150)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [radius, smooth, feather, contrast, shift])
  const ok = () => {
    if (timer.current) clearTimeout(timer.current)
    close()
    void actions.finishRefine(settings, output)
  }
  const cancel = () => {
    if (timer.current) clearTimeout(timer.current)
    close()
    void actions.cancelRefine()
  }
  useEnter(ok)
  useCancel(cancel)
  const slider = (label: string, value: number, min: number, max: number, unit: string, set: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v}${unit}`} onChange={set} width={180} />
    </Field>
  )
  return (
    <div className="dialog-backdrop passthrough">
      <div className="dialog">
        <div className="dialog-title">Select and Mask</div>
        <div className="dialog-body column adjust">
          <span className="muted">View Mode</span>
          <Radios<'1' | '2' | '3'> value={view} options={REFINE_VIEWS} onChange={setView} />
          <span className="muted">Edge Detection</span>
          {slider('Radius:', radius, 0, 250, ' px', setRadius)}
          <span className="muted">Global Refinements</span>
          {slider('Smooth:', smooth, 0, 100, '', setSmooth)}
          {slider('Feather:', feather, 0, 250, ' px', setFeather)}
          {slider('Contrast:', contrast, 0, 100, '%', setContrast)}
          {slider('Shift Edge:', shift, -100, 100, '%', setShift)}
          <span className="muted">Output Settings</span>
          <Field label="Output To:">
            <Dropdown<'selection' | 'layer_mask'>
              value={output}
              options={[
                { id: 'selection', label: 'Selection' },
                { id: 'layer_mask', label: 'Layer Mask' },
              ]}
              onChange={setOutput}
              width={180}
            />
          </Field>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={cancel}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

import { useEffect, useRef, useState } from 'react'
import * as actions from '../../../actions/index.ts'
import { store, useApp, useDoc } from '../../../state/store.ts'
import type { Adjustment } from '../../../model/types.ts'
import type { SelectionMode } from '../../../state/store.ts'
import { Check, Dropdown, Field, fieldKeys, NumberField, Section, Slider } from '../../widgets/widgets.tsx'
import { SliderField } from '../../widgets/sliderField.tsx'
import { DialogFrame, close, Radios } from '../frame.tsx'
import { useAdjustPreview } from '../image/adjust.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

export function FeatherDialog() {
  const keep = useDialogValues()
  const [radius, setRadius] = keep(5)
  const valid = radius > 0 && radius <= 250
  const ok = () => {
    if (!valid) return
    close()
    actions.featherSelection(radius)
  }
  return (
    <DialogFrame title="Feather Selection" buttons={{ ok: { run: ok, disabled: !valid } }}>
      <div className="dialog-form">
        <Field label="Feather Radius:">
          <NumberField className="num" value={radius} min={1} max={250} live autoFocus onChange={setRadius} />
        </Field>
        <span className="muted">pixels</span>
      </div>
      <Check label="Apply effect at canvas bounds" checked={false} disabled />
    </DialogFrame>
  )
}

const NEW_CHANNEL = '__new__'

export function SaveSelectionDialog() {
  const doc = useDoc()
  const channels = (doc?.channels ?? []).filter((c) => !c.quick_mask)
  const keep = useDialogValues()
  const [channel, setChannel] = keep<string>(NEW_CHANNEL)
  const [name, setName] = keep('')
  const [mode, setMode] = keep<SelectionMode>('replace')
  const isNew = channel === NEW_CHANNEL
  const ok = () => {
    close()
    actions.saveSelection(isNew ? { name: name.trim() } : { channel, mode })
  }
  return (
    <DialogFrame title="Save Selection" buttons={{ ok }}>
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
          <input value={isNew ? name : ''} disabled={!isNew} onChange={(e) => setName(e.target.value)} onKeyDown={fieldKeys} />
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
    </DialogFrame>
  )
}

export function LoadSelectionDialog() {
  const doc = useDoc()
  const channels = (doc?.channels ?? []).filter((c) => !c.quick_mask)
  const keep = useDialogValues()
  const [channel, setChannel] = keep<string>(channels[0]?.id ?? '')
  const [invert, setInvert] = keep(false)
  const [mode, setMode] = keep<SelectionMode>('replace')
  const hasSelection = !!doc?.selection
  const ok = () => {
    if (!channel) return
    close()
    actions.loadSelection(channel, mode, invert)
  }
  return (
    <DialogFrame title="Load Selection" buttons={{ ok: { run: ok, disabled: !channel } }}>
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
    </DialogFrame>
  )
}

export function ModifySelectionDialog() {
  const kind = useApp((s) => s.modifyKind)
  const spec = actions.MODIFY_LABELS[kind]
  const keep = useDialogValues()
  const [radius, setRadius] = keep(kind === 'border' ? 10 : 5)
  const valid = radius >= 1 && radius <= spec.max
  const ok = () => {
    if (!valid) return
    close()
    actions.modifySelection(kind, radius)
  }
  return (
    <DialogFrame title={spec.title} buttons={{ ok: { run: ok, disabled: !valid } }}>
      <div className="dialog-form">
        <Field label={spec.field}>
          <NumberField className="num" value={radius} min={1} max={spec.max} live autoFocus onChange={setRadius} />
        </Field>
        <span className="muted">pixels</span>
      </div>
      <Check label="Apply effect at canvas bounds" checked={false} disabled />
    </DialogFrame>
  )
}

export function StrokeSelectionDialog() {
  const fg = useApp((s) => s.fg)
  const keep = useDialogValues()
  const [width, setWidth] = keep(1)
  const [location, setLocation] = keep<'inside' | 'center' | 'outside'>('center')
  const [opacity, setOpacity] = keep(100)
  const valid = width >= 1 && width <= 250
  const ok = () => {
    if (!valid) return
    close()
    actions.strokeSelection(width, fg, location, opacity / 100)
  }
  return (
    <DialogFrame title="Stroke" buttons={{ ok: { run: ok, disabled: !valid } }}>
      <div className="dialog-section">Stroke</div>
      <div className="dialog-form">
        <Field label="Width:">
          <NumberField className="num" value={width} min={1} max={250} live autoFocus onChange={setWidth} />
          <span className="field-unit">px</span>
        </Field>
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
    </DialogFrame>
  )
}

export function ColorRangeDialog() {
  const doc = useDoc()
  const samples = useApp((s) => s.colorSamples)
  const keep = useDialogValues()
  const [kind, setKind] = keep<actions.ColorRangeKind>('sampled')
  const [fuzziness, setFuzziness] = keep(40)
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
  return (
    <DialogFrame title="Color Range" passthrough buttons={{ ok: { run: ok, disabled: kind === 'sampled' && samples.length === 0 } }}>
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
    </DialogFrame>
  )
}

export function ReplaceColorDialog() {
  const doc = useDoc()
  const samples = useApp((s) => s.colorSamples)
  const keep = useDialogValues()
  const [fuzziness, setFuzziness] = keep(40)
  const [hue, setHue] = keep(0)
  const [saturation, setSaturation] = keep(0)
  const [lightness, setLightness] = keep(0)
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
  return (
    <DialogFrame title="Replace Color" passthrough buttons={{ ok: { run: ok, disabled: !sample }, preview: { checked: preview, onChange: setPreview } }}>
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
    </DialogFrame>
  )
}

const REFINE_VIEWS = [
  { id: 'onion', label: 'Onion Skin (O)', view: 5 },
  { id: 'ants', label: 'Marching Ants (M)', view: 0 },
  { id: 'overlay', label: 'Overlay (V)', view: 1 },
  { id: 'black', label: 'On Black (A)', view: 2 },
  { id: 'white', label: 'On White (T)', view: 3 },
  { id: 'bw', label: 'Black & White (K)', view: 4 },
  { id: 'layers', label: 'On Layers (Y)', view: 6 },
] as const

type RefineViewId = (typeof REFINE_VIEWS)[number]['id']

const REFINE_OUTPUTS: readonly { id: actions.RefineOutput; label: string; layer: boolean }[] = [
  { id: 'selection', label: 'Selection', layer: false },
  { id: 'layer_mask', label: 'Layer Mask', layer: false },
  { id: 'new_layer', label: 'New Layer', layer: true },
  { id: 'new_layer_mask', label: 'New Layer with Layer Mask', layer: true },
  { id: 'new_document', label: 'New Document', layer: true },
  { id: 'new_document_mask', label: 'New Document with Layer Mask', layer: true },
]

export function SelectAndMaskDialog() {
  const keep = useDialogValues()
  const [storedView, setView] = keep<string>('overlay')
  const view: RefineViewId = REFINE_VIEWS.find((v) => v.id === storedView)?.id ?? 'overlay'
  const [radius, setRadius] = keep(0)
  const [smartRadius, setSmartRadius] = keep(false)
  const [smooth, setSmooth] = keep(0)
  const [feather, setFeather] = keep(0)
  const [contrast, setContrast] = keep(0)
  const [shift, setShift] = keep(0)
  const [decontaminate, setDecontaminate] = keep(false)
  const [amount, setAmount] = keep(100)
  const [storedOutput, setOutput] = keep<string>('selection')
  const [showEdge, setShowEdge] = useState(false)
  const [showOriginal, setShowOriginal] = useState(false)
  const strokes = useApp((s) => s.selectMask?.strokes)
  const choice = REFINE_OUTPUTS.find((o) => o.id === storedOutput) ?? REFINE_OUTPUTS[0]!
  const output = decontaminate && !choice.layer ? 'new_layer_mask' : choice.id
  const settings: actions.RefineSettings = { radius, smartRadius, smooth, feather, contrast, shift, decontaminate: decontaminate ? amount : 0 }
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  useEffect(() => {
    actions.setSelectMask({ strokes: [], live: null, pending: null })
    return () => actions.setSelectMask(null)
  }, [])
  useEffect(() => {
    store.set({ selectionView: REFINE_VIEWS.find((v) => v.id === view)?.view ?? 1 })
  }, [view])
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewRefine(settings, { showEdge, showOriginal }), strokes?.length ? 0 : 150)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [radius, smartRadius, smooth, feather, contrast, shift, strokes, showEdge, showOriginal])
  useEffect(() => {
    const keys = (e: KeyboardEvent) => {
      if (e.target instanceof HTMLElement && e.target.closest('input, textarea')) return
      const k = e.key.toLowerCase()
      if ((e.metaKey || e.ctrlKey) && k === 'z' && !e.shiftKey && !e.altKey) {
        if (actions.undoSelectMaskStroke()) {
          e.preventDefault()
          e.stopPropagation()
        }
        return
      }
      if (e.metaKey || e.ctrlKey || e.altKey) return
      const pick = REFINE_VIEWS.find((v) => v.label.endsWith(`(${k.toUpperCase()})`))
      if (pick) setView(pick.id)
      else if (k === 'f') setView(REFINE_VIEWS[(REFINE_VIEWS.findIndex((v) => v.id === view) + 1) % REFINE_VIEWS.length]!.id)
      else if (k === 'j') setShowEdge((v) => !v)
      else if (k === 'p') setShowOriginal((v) => !v)
      else if (k === 'r') actions.setSelectMask({ tool: 'refine' })
      else if (k === 'b') actions.setSelectMask({ tool: 'brush' })
      else if (k === '[' || k === ']') {
        const size = store.state.selectMask?.size ?? 60
        actions.setSelectMask({ size: Math.max(1, Math.min(2500, Math.round(k === ']' ? size * 1.2 + 1 : size / 1.2))) })
      } else return
      e.preventDefault()
      e.stopPropagation()
    }
    window.addEventListener('keydown', keys, true)
    return () => window.removeEventListener('keydown', keys, true)
  }, [view])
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
  const slider = (label: string, value: number, min: number, max: number, unit: string, set: (v: number) => void, step = 1) => (
    <SliderField label={label} value={value} min={min} max={max} step={step} unit={unit} onChange={set} width={196} />
  )
  return (
    <DialogFrame title="Select and Mask" className="select-mask" body="dialog-body" passthrough buttons={{ ok, cancel }}>
      <Section id="selectMask.view" title="View Mode">
        <div className="select-mask-view">
          <div className="rows">
            <Field label="View:">
              <Dropdown<string> value={view} options={REFINE_VIEWS} onChange={setView} width={196} />
            </Field>
          </div>
          <div className="select-mask-checks">
            <Check label="Show Edge (J)" checked={showEdge} onChange={setShowEdge} />
            <Check label="Show Original (P)" checked={showOriginal} onChange={setShowOriginal} />
            <Check label="High Quality Preview" checked={false} disabled />
          </div>
        </div>
      </Section>
      <Section id="selectMask.edge" title="Edge Detection">
        <div className="rows">
          {slider('Radius:', radius, 0, 250, ' px', setRadius)}
          <Field label="">
            <Check label="Smart Radius" checked={smartRadius} onChange={setSmartRadius} disabled={radius === 0} />
          </Field>
        </div>
      </Section>
      <Section id="selectMask.global" title="Global Refinements">
        <div className="rows">
          {slider('Smooth:', smooth, 0, 100, '', setSmooth)}
          {slider('Feather:', feather, 0, 250, ' px', setFeather, 0.1)}
          {slider('Contrast:', contrast, 0, 100, '%', setContrast)}
          {slider('Shift Edge:', shift, -100, 100, '%', setShift)}
        </div>
      </Section>
      <Section id="selectMask.output" title="Output Settings">
        <div className="rows">
          <Field label="">
            <Check label="Decontaminate Colors" checked={decontaminate} onChange={setDecontaminate} />
          </Field>
          <Field label="Amount:">
            <span className={decontaminate ? undefined : 'disabled-group'}>
              <Slider value={amount} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => decontaminate && setAmount(v)} width={196} />
            </span>
          </Field>
          <Field label="Output To:">
            <Dropdown<string>
              value={output}
              options={REFINE_OUTPUTS.filter((o) => o.layer || !decontaminate)}
              onChange={setOutput}
              width={196}
            />
          </Field>
        </div>
      </Section>
    </DialogFrame>
  )
}

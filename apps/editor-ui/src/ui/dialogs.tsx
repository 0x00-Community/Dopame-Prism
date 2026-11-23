import { useEffect, useRef, useState, type ReactNode } from 'react'
import * as actions from '../core/actions.ts'
import { discardJournals, recoverJournals } from '../core/recovery.ts'
import { store, useApp, useDoc } from '../core/store.ts'
import { addGuide } from '../core/guides.ts'
import { Check } from './chrome.tsx'
import { defaultAdjustment } from '../core/adjustments.ts'
import { BLEND_MODES, type Adjustment, type AdjustKind, type BlendMode, type FilterPreview } from '../core/types.ts'
import type { SelectionMode } from '../core/store.ts'
import { AdjustControls, NumberBox } from './adjustControls.tsx'
import { Dropdown, Field, Icon, ImageCanvas, Slider } from './widgets.tsx'
import { patternThumb } from '../core/patterns.ts'

type Resample = 'bicubic' | 'bilinear' | 'nearest'

const RESAMPLE: ReadonlyArray<{ id: Resample; label: string }> = [
  { id: 'bicubic', label: 'Bicubic (smooth gradients)' },
  { id: 'bilinear', label: 'Bilinear' },
  { id: 'nearest', label: 'Nearest Neighbor (hard edges)' },
]

function megabytes(w: number, h: number): string {
  return `${((w * h * 3) / 2 ** 20).toFixed(1)}M`
}

function digits(value: string): number {
  return Number(value.replace(/[^\d]/g, '')) || 0
}

export function useEnter(run: () => void): void {
  const latest = useRef(run)
  latest.current = run
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Enter') return
      e.preventDefault()
      latest.current()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
}

// Escape runs the open dialog's Cancel when it has one, so a dialog that previews
// through history steps (Layer Style, Fade) undoes them instead of keeping them.
let dialogCancel: (() => void) | null = null

export function useCancel(run: () => void): void {
  const latest = useRef(run)
  latest.current = run
  useEffect(() => {
    const own = () => latest.current()
    dialogCancel = own
    return () => {
      if (dialogCancel === own) dialogCancel = null
    }
  }, [])
}

export function cancelDialog(): void {
  if (dialogCancel) dialogCancel()
  else store.set({ dialog: null })
}

function close(): void {
  store.set({ dialog: null })
}

function useHistogram(): Uint32Array | null {
  const [bins, setBins] = useState<Uint32Array | null>(null)
  useEffect(() => {
    void actions.layerHistogram().then(setBins)
  }, [])
  return bins
}

function useAdjustPreview(adj: Adjustment, preview: boolean): void {
  useEffect(() => {
    actions.previewAdjust(preview ? adj : null)
  }, [JSON.stringify(adj), preview])
  useEffect(() => () => actions.previewAdjust(null), [])
}

// Image > Adjustments: the shared controls with Preview, applied destructively on OK.
function AdjustDialog({ kind, title, size }: { kind: AdjustKind; title: string; size?: 'medium' }) {
  const bins = useHistogram()
  const [adj, setAdj] = useState<Adjustment>(() => initialAdjustment(kind))
  const [preview, setPreview] = useState(true)
  useAdjustPreview(adj, preview)
  const ok = () => {
    close()
    actions.applyAdjust(adj)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className={size ? `dialog ${size}` : 'dialog'}>
        <div className="dialog-title">{title}</div>
        <div className="dialog-body column adjust">
          <AdjustControls adj={adj} onChange={setAdj} bins={bins} />
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export const LevelsDialog = () => <AdjustDialog kind="levels" title="Levels" size="medium" />
export const HueSaturationDialog = () => <AdjustDialog kind="hue_saturation" title="Hue/Saturation" size="medium" />
export const ThresholdDialog = () => <AdjustDialog kind="threshold" title="Threshold" size="medium" />
export const CurvesDialog = () => <AdjustDialog kind="curves" title="Curves" size="medium" />
export const BrightnessContrastDialog = () => <AdjustDialog kind="brightness_contrast" title="Brightness/Contrast" size="medium" />
export const PosterizeDialog = () => <AdjustDialog kind="posterize" title="Posterize" />
export const ExposureDialog = () => <AdjustDialog kind="exposure" title="Exposure" size="medium" />
export const VibranceDialog = () => <AdjustDialog kind="vibrance" title="Vibrance" size="medium" />
export const ColorBalanceDialog = () => <AdjustDialog kind="color_balance" title="Color Balance" size="medium" />
export const BlackWhiteDialog = () => <AdjustDialog kind="black_white" title="Black and White" size="medium" />
export const GradientMapDialog = () => <AdjustDialog kind="gradient_map" title="Gradient Map" size="medium" />
export const PhotoFilterDialog = () => <AdjustDialog kind="photo_filter" title="Photo Filter" size="medium" />
export const ChannelMixerDialog = () => <AdjustDialog kind="channel_mixer" title="Channel Mixer" size="medium" />
export const SelectiveColorDialog = () => <AdjustDialog kind="selective_color" title="Selective Color" size="medium" />

// Photoshop's Gradient Map starts from the foreground and background colors.
function initialAdjustment(kind: AdjustKind): Adjustment {
  if (kind !== 'gradient_map') return defaultAdjustment(kind)
  const { fg, bg } = store.state
  return { kind, params: { from_r: fg[0], from_g: fg[1], from_b: fg[2], to_r: bg[0], to_g: bg[1], to_b: bg[2] } }
}

// Edit > Fill… (Photoshop's dialog: Contents, Opacity; other blending modes are not in v1).
export function FillDialog() {
  const [contents, setContents] = useState<'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern'>('fg')
  const [opacity, setOpacity] = useState(100)
  const patterns = useApp((s) => s.patterns)
  const [pattern, setPattern] = useState(patterns[0]?.id ?? '')
  const ok = () => {
    store.set({ dialog: null })
    actions.fillWith(contents, opacity / 100, pattern)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Fill</div>
        <div className="dialog-body column adjust">
          <Field label="Contents:">
            <Dropdown<'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern'>
              value={contents}
              options={[
                { id: 'fg', label: 'Foreground Color' },
                { id: 'bg', label: 'Background Color' },
                { id: 'pattern', label: 'Pattern' },
                { id: 'black', label: 'Black' },
                { id: 'gray', label: '50% Gray' },
                { id: 'white', label: 'White' },
              ]}
              width={180}
              onChange={setContents}
            />
          </Field>
          {contents === 'pattern' ? (
            <Field label="Custom Pattern:">
              <span className="pattern-picker">
                {patterns.map((p) => (
                  <span key={p.id} className={p.id === pattern ? 'pattern-swatch selected' : 'pattern-swatch'} title={`${p.name} (${p.w} × ${p.h})`} onPointerUp={() => setPattern(p.id)}>
                    <ImageCanvas width={32} height={32} data={patternThumb(p, 32)} />
                  </span>
                ))}
              </span>
            </Field>
          ) : null}
          <span className="muted">Blending</span>
          <Field label="Mode:">
            <span className="field-static">Normal</span>
          </Field>
          <Field label="Opacity:">
            <Slider value={opacity} min={1} max={100} format={(v) => `${v}%`} onChange={setOpacity} width={200} />
          </Field>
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

// Edit > Fade: Opacity and Mode for the last step's result; previews through commits.
export function FadeDialog() {
  const [target] = useState(() => actions.fadeTarget())
  const [opacity, setOpacity] = useState(100)
  const [mode, setMode] = useState<BlendMode>('normal')
  const [preview, setPreview] = useState(true)
  const committed = useRef(false)
  const chain = useRef<Promise<void>>(Promise.resolve())
  const push = (o: number, m: BlendMode) => {
    if (!target) return
    chain.current = chain.current.then(() => {
      const first = !committed.current
      committed.current = true
      return actions.previewFade(target, o / 100, m, first)
    })
  }
  useEffect(() => {
    if (preview && (committed.current || opacity !== 100 || mode !== 'normal')) push(opacity, mode)
  }, [opacity, mode, preview])
  const cancel = () => {
    store.set({ dialog: null })
    if (committed.current) void chain.current.then(() => actions.undo())
  }
  const ok = () => {
    store.set({ dialog: null })
    if (!preview || !committed.current) push(opacity, mode)
  }
  useEnter(ok)
  useCancel(cancel)
  if (!target) {
    return (
      <div className="dialog-backdrop">
        <div className="dialog small">
          <div className="dialog-title">Fade</div>
          <div className="dialog-body">There is no step to fade.</div>
          <div className="dialog-actions">
            <button className="primary" onPointerUp={() => store.set({ dialog: null })}>
              OK
            </button>
          </div>
        </div>
      </div>
    )
  }
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Fade</div>
        <div className="dialog-body column adjust">
          <Field label="Opacity:">
            <Slider value={opacity} min={0} max={100} format={(v) => `${v}%`} onChange={setOpacity} width={220} />
          </Field>
          <Field label="Mode:">
            <Dropdown<BlendMode> value={mode} options={BLEND_MODES} width={160} onChange={setMode} />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={cancel}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

// Image > Trim… (Photoshop's dialog).
export function TrimDialog() {
  const [basis, setBasis] = useState<'transparent' | 'topLeft' | 'bottomRight'>('topLeft')
  const [sides, setSides] = useState({ top: true, bottom: true, left: true, right: true })
  const ok = () => {
    store.set({ dialog: null })
    void actions.trimImage(basis, sides)
  }
  useEnter(ok)
  const side = (key: keyof typeof sides, label: string) => <Check label={label} checked={sides[key]} onChange={(v) => setSides({ ...sides, [key]: v })} />
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Trim</div>
        <div className="dialog-body column adjust">
          <span className="muted">Based On</span>
          <Check label="Transparent Pixels" checked={basis === 'transparent'} onChange={() => setBasis('transparent')} />
          <Check label="Top Left Pixel Color" checked={basis === 'topLeft'} onChange={() => setBasis('topLeft')} />
          <Check label="Bottom Right Pixel Color" checked={basis === 'bottomRight'} onChange={() => setBasis('bottomRight')} />
          <span className="muted">Trim Away</span>
          {side('top', 'Top')}
          {side('bottom', 'Bottom')}
          {side('left', 'Left')}
          {side('right', 'Right')}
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

// View > New Guide… (orientation, position in px).
export function NewGuideDialog() {
  const [axis, setAxis] = useState<'h' | 'v'>('h')
  const [text, setText] = useState('0')
  const ok = () => {
    const doc = store.doc
    const v = Math.round(Number(text))
    store.set({ dialog: null })
    if (doc && Number.isFinite(v)) {
      addGuide(doc, axis, v)
      store.set({ showGuides: true })
    }
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">New Guide</div>
        <div className="dialog-body column adjust">
          <span className="muted">Orientation</span>
          <Check label="Horizontal" checked={axis === 'h'} onChange={() => setAxis('h')} />
          <Check label="Vertical" checked={axis === 'v'} onChange={() => setAxis('v')} />
          <Field label="Position:">
            <input className="props-input" value={text} onChange={(e) => setText(e.target.value)} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} /> px
          </Field>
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

// A column of radio buttons (Photoshop's "Operation" groups).
function Radios<T extends string>({ value, options, onChange }: { value: T; options: readonly { id: T; label: string; disabled?: boolean }[]; onChange: (v: T) => void }) {
  return (
    <div className="radios">
      {options.map((o) => (
        <span key={o.id} className={['radio', o.id === value ? 'on' : '', o.disabled ? 'disabled' : ''].join(' ')} onPointerUp={() => !o.disabled && onChange(o.id)}>
          <span className="radio-dot" />
          {o.label}
        </span>
      ))}
    </div>
  )
}

const NEW_CHANNEL = '__new__'

// Select > Save Selection (Photoshop's dialog: destination, then operation).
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

// Select > Load Selection: source channel, invert, then how it meets the current selection.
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

// Select > Modify > Border / Smooth / Expand / Contract (Photoshop: one number field).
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

// Edit > Stroke (Photoshop's dialog: Stroke, Location, Blending).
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

// Select > Color Range: click the image to sample (Shift adds), fuzziness, a live
// grey preview of what will be selected. The dialog does not block the canvas.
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

// Image > Adjustments > Replace Color: click the image to pick the colour, Fuzziness
// widens the match (grey preview as in Color Range), Hue / Saturation / Lightness
// change what matches. The dialog leaves the canvas clickable.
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

export function ImageSizeDialog() {
  const doc = useDoc()
  const W = doc?.snapshot.width ?? 1
  const H = doc?.snapshot.height ?? 1
  const [w, setW] = useState(W)
  const [h, setH] = useState(H)
  const [linked, setLinked] = useState(true)
  const [resample, setResample] = useState<Resample>('bicubic')
  const valid = w >= 1 && h >= 1 && w <= 16384 && h <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (w !== W || h !== H) actions.resizeImage(w, h, resample)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Image Size</div>
        <div className="dialog-body column">
          <div className="muted">
            Image Size: {megabytes(w, h)} (was {megabytes(W, H)}) · Dimensions: {W} px × {H} px
          </div>
          <div className="size-grid">
            <span className={linked ? 'size-link on' : 'size-link'} title="Constrain proportions" onPointerUp={() => setLinked(!linked)}>
              <Icon name="link" size={14} />
            </span>
            <div className="dialog-form">
              <Field label="Width">
                <input
                  value={String(w)}
                  onChange={(e) => {
                    const v = digits(e.target.value)
                    setW(v)
                    if (linked) setH(Math.max(1, Math.round((v * H) / W)))
                  }}
                  onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()}
                />
              </Field>
              <Field label="Height">
                <input
                  value={String(h)}
                  onChange={(e) => {
                    const v = digits(e.target.value)
                    setH(v)
                    if (linked) setW(Math.max(1, Math.round((v * W) / H)))
                  }}
                  onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()}
                />
              </Field>
              <Field label="Resample">
                <Dropdown<Resample> value={resample} options={RESAMPLE} onChange={setResample} width={210} />
              </Field>
            </div>
          </div>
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

const ANCHORS: ReadonlyArray<readonly [number, number]> = [
  [0, 0],
  [0.5, 0],
  [1, 0],
  [0, 0.5],
  [0.5, 0.5],
  [1, 0.5],
  [0, 1],
  [0.5, 1],
  [1, 1],
]

export function CanvasSizeDialog() {
  const doc = useDoc()
  const W = doc?.snapshot.width ?? 1
  const H = doc?.snapshot.height ?? 1
  const [w, setW] = useState(W)
  const [h, setH] = useState(H)
  const [relative, setRelative] = useState(false)
  const [anchor, setAnchor] = useState<readonly [number, number]>([0.5, 0.5])
  const width = relative ? W + w : w
  const height = relative ? H + h : h
  const valid = width >= 1 && height >= 1 && width <= 16384 && height <= 16384
  const ok = () => {
    if (!valid) return
    close()
    if (width !== W || height !== H) actions.resizeCanvas(width, height, anchor)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Canvas Size</div>
        <div className="dialog-body column">
          <div className="muted">
            Current Size: {megabytes(W, H)} · Width: {W} px · Height: {H} px
          </div>
          <div className="muted">New Size: {megabytes(Math.max(width, 0), Math.max(height, 0))}</div>
          <div className="size-grid">
            <div className="dialog-form">
              <Field label="Width">
                <input value={String(w)} onChange={(e) => setW((e.target.value.trim().startsWith('-') ? -1 : 1) * digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
              </Field>
              <Field label="Height">
                <input value={String(h)} onChange={(e) => setH((e.target.value.trim().startsWith('-') ? -1 : 1) * digits(e.target.value))} onKeyDown={(e) => e.key !== 'Enter' && e.stopPropagation()} />
              </Field>
              <Check
                label="Relative"
                checked={relative}
                onChange={(v) => {
                  setRelative(v)
                  setW(v ? 0 : W)
                  setH(v ? 0 : H)
                }}
              />
            </div>
            <div className="anchor-block">
              <span className="muted">Anchor:</span>
              <div className="anchor-grid">
                {ANCHORS.map((a) => (
                  <span key={a.join(',')} className={a[0] === anchor[0] && a[1] === anchor[1] ? 'anchor on' : 'anchor'} onPointerUp={() => setAnchor(a)} />
                ))}
              </div>
            </div>
          </div>
          <div className="muted">Canvas extension color: Background (on the Background layer; other layers get transparency)</div>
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

const RADIUS_MIN = 0.1
const RADIUS_MAX = 250
const RADIUS_TICKS = 1000

function radiusOf(tick: number): number {
  return Math.round(RADIUS_MIN * (RADIUS_MAX / RADIUS_MIN) ** (tick / RADIUS_TICKS) * 10) / 10
}

function tickOf(radius: number): number {
  return Math.round((RADIUS_TICKS * Math.log(radius / RADIUS_MIN)) / Math.log(RADIUS_MAX / RADIUS_MIN))
}

function clampFloat(text: string, min: number, max: number, fallback: number): number {
  const v = parseFloat(text)
  return Number.isFinite(v) ? Math.min(max, Math.max(min, v)) : fallback
}

function useFilterPreview(filter: FilterPreview, preview: boolean): () => void {
  const applied = useRef(false)
  useEffect(() => {
    actions.previewFilter(preview ? filter : null)
  }, [JSON.stringify(filter), preview])
  useEffect(
    () => () => {
      if (!applied.current) actions.previewFilter(null)
    },
    [],
  )
  return () => {
    applied.current = true
    actions.applyFilter(filter)
    close()
  }
}

function RadiusField({ text, onText, fallback }: { text: string; onText: (v: string) => void; fallback: number }) {
  const radius = clampFloat(text, RADIUS_MIN, RADIUS_MAX, fallback)
  return (
    <>
      <Field label="Radius:">
        <NumberBox value={text} onChange={onText} width={64} />
        <span className="field-unit">Pixels</span>
      </Field>
      <Slider value={tickOf(radius)} min={0} max={RADIUS_TICKS} onChange={(t) => onText(String(radiusOf(t)))} width={260} />
    </>
  )
}

export function GaussianBlurDialog() {
  const [text, setText] = useState('1.0')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'gaussian_blur', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 1) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Gaussian Blur</div>
        <div className="dialog-body column adjust">
          <RadiusField text={text} onText={setText} fallback={1} />
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

// Filter > Blur > Box Blur (protocol §5.11): the mean over a (2r + 1)² square.
export function BoxBlurDialog() {
  const [radius, setRadius] = useState(10)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'box_blur', radius }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Box Blur</div>
        <div className="dialog-body column adjust">
          <Field label="Radius:">
            <Slider value={radius} min={1} max={200} format={(v) => `${v} px`} onChange={setRadius} width={220} />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

// Filter > Blur > Motion Blur (protocol §5.11): the mean along a line.
export function MotionBlurDialog() {
  const [angle, setAngle] = useState(0)
  const [distance, setDistance] = useState(10)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'motion_blur', radius: 1, angle, distance }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Motion Blur</div>
        <div className="dialog-body column adjust">
          <Field label="Angle:">
            <Slider value={angle} min={-90} max={90} format={(v) => `${v}°`} onChange={setAngle} width={220} />
          </Field>
          <Field label="Distance:">
            <Slider value={distance} min={1} max={500} format={(v) => `${v} px`} onChange={setDistance} width={220} />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

function FilterDialog({ title, preview, setPreview, ok, children }: { title: string; preview: boolean; setPreview: (v: boolean) => void; ok: () => void; children: ReactNode }) {
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">{title}</div>
        <div className="dialog-body column adjust">
          {children}
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

// Filter > Other > High Pass (protocol §5.11): 128 plus the detail a Gaussian blur removes.
export function HighPassDialog() {
  const [text, setText] = useState('10.0')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'high_pass', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 10) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="High Pass" preview={preview} setPreview={setPreview} ok={ok}>
      <RadiusField text={text} onText={setText} fallback={10} />
    </FilterDialog>
  )
}

// Filter > Other > Minimum / Maximum (protocol §5.11): the darkest / lightest value in a square.
export function ExtremeDialog({ kind }: { kind: 'minimum' | 'maximum' }) {
  const [radius, setRadius] = useState(1)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind, radius }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title={kind === 'minimum' ? 'Minimum' : 'Maximum'} preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={1} max={500} format={(v) => `${v} px`} onChange={setRadius} width={220} />
      </Field>
      <Field label="Preserve:">
        <span className="field-static">Squareness</span>
      </Field>
    </FilterDialog>
  )
}

// Filter > Stylize > Emboss (protocol §5.11): grey relief lit from Angle.
export function EmbossDialog() {
  const [angle, setAngle] = useState(135)
  const [height, setHeight] = useState(3)
  const [amount, setAmount] = useState(100)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'emboss', radius: 1, angle, height, amount: amount / 100 }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Emboss" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Angle:">
        <Slider value={angle} min={-180} max={180} format={(v) => `${v}°`} onChange={setAngle} width={220} />
      </Field>
      <Field label="Height:">
        <Slider value={height} min={1} max={10} format={(v) => `${v} px`} onChange={setHeight} width={220} />
      </Field>
      <Field label="Amount:">
        <Slider value={amount} min={1} max={500} format={(v) => `${v}%`} onChange={setAmount} width={220} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Pixelate > Mosaic (protocol §5.11): square cells of Cell Size from the
// canvas origin, each the mean of its pixels.
export function MosaicDialog() {
  const [cell, setCell] = useState(8)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'mosaic', radius: 1, cell }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Mosaic" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Cell Size:">
        <Slider value={cell} min={2} max={200} format={(v) => `${v} square`} onChange={setCell} width={240} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Noise > Median (protocol §5.11): each channel the median of the square of
// Radius around the pixel.
export function MedianDialog() {
  const [radius, setRadius] = useState(2)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'median', radius }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Median" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={1} max={100} format={(v) => `${v} px`} onChange={setRadius} width={240} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Other > Offset (protocol §5.11): shift the layer; Undefined Areas says what
// fills the uncovered side (Wrap Around makes seamless tiles).
export function OffsetDialog() {
  const doc = useDoc()
  const w = doc?.snapshot.width ?? 1
  const h = doc?.snapshot.height ?? 1
  const [dx, setDx] = useState(Math.round(w / 2))
  const [dy, setDy] = useState(Math.round(h / 2))
  const [undefinedAreas, setUndefined] = useState<'transparent' | 'repeat' | 'wrap'>('wrap')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'offset', radius: 1, offsetX: dx, offsetY: dy, undefinedAreas }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Offset" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Horizontal:">
        <Slider value={dx} min={-w} max={w} format={(v) => `${v} px right`} onChange={setDx} width={240} />
      </Field>
      <Field label="Vertical:">
        <Slider value={dy} min={-h} max={h} format={(v) => `${v} px down`} onChange={setDy} width={240} />
      </Field>
      <span className="muted">Undefined Areas</span>
      <Check label="Set to Transparent" checked={undefinedAreas === 'transparent'} onChange={() => setUndefined('transparent')} />
      <Check label="Repeat Edge Pixels" checked={undefinedAreas === 'repeat'} onChange={() => setUndefined('repeat')} />
      <Check label="Wrap Around" checked={undefinedAreas === 'wrap'} onChange={() => setUndefined('wrap')} />
    </FilterDialog>
  )
}

// Filter > Noise > Dust & Scratches (protocol §5.11): Median of Radius, applied only
// where it differs from the pixel by more than Threshold levels.
export function DustScratchesDialog() {
  const [radius, setRadius] = useState(1)
  const [threshold, setThreshold] = useState(0)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'dust_scratches', radius, threshold }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Dust & Scratches" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Radius:">
        <Slider value={radius} min={1} max={100} format={(v) => `${v} px`} onChange={setRadius} width={240} />
      </Field>
      <Field label="Threshold:">
        <Slider value={threshold} min={0} max={255} format={(v) => `${v} levels`} onChange={setThreshold} width={240} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Other > HSB/HSL (protocol §5.11): Input Mode RGB; Row Order HSB or HSL is
// written into the red, green and blue channels.
export function HsbHslDialog() {
  const [mode, setMode] = useState<'hsb' | 'hsl'>('hsb')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'hsb_hsl', radius: 1, hsMode: mode }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="HSB/HSL Parameters" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="muted">Input Mode: RGB</span>
      <span className="muted">Row Order</span>
      <Check label="HSB" checked={mode === 'hsb'} onChange={() => setMode('hsb')} />
      <Check label="HSL" checked={mode === 'hsl'} onChange={() => setMode('hsl')} />
    </FilterDialog>
  )
}

// Filter > Render > Fibers (protocol §5.11): vertical fibres between the background
// and foreground colours; Randomize draws a new seed.
export function FibersDialog() {
  const [variance, setVariance] = useState(16)
  const [strength, setStrength] = useState(4)
  const [seed, setSeed] = useState(() => Math.floor(Math.random() * 2 ** 31))
  const [preview, setPreview] = useState(true)
  const foreground = useApp((s) => s.fg)
  const background = useApp((s) => s.bg)
  const filter: FilterPreview = { kind: 'fibers', radius: 1, variance, strength, seed, foreground, background }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Fibers" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Variance:">
        <Slider value={variance} min={1} max={64} format={(v) => `${v}`} onChange={setVariance} width={220} />
      </Field>
      <Field label="Strength:">
        <Slider value={strength} min={1} max={64} format={(v) => `${v}`} onChange={setStrength} width={220} />
      </Field>
      <button onPointerUp={() => setSeed(Math.floor(Math.random() * 2 ** 31))}>Randomize</button>
    </FilterDialog>
  )
}

// Filter > Other > Custom (protocol §5.11): a 5x5 convolution with Scale and Offset;
// starts as Photoshop's sharpen example (5 in the centre, -1 around it).
export function CustomFilterDialog() {
  const [cells, setCells] = useState<string[]>(() => Array.from({ length: 25 }, (_, i) => (i === 12 ? '5' : [7, 11, 13, 17].includes(i) ? '-1' : '')))
  const [scale, setScale] = useState('1')
  const [offset, setOffset] = useState('0')
  const [preview, setPreview] = useState(true)
  const num = (s: string, lo: number, hi: number, fallback: number) => {
    const v = Number.parseInt(s, 10)
    return Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : fallback
  }
  const kernel = cells.map((c) => num(c, -999, 999, 0))
  const filter: FilterPreview = { kind: 'custom', radius: 1, kernel, scale: num(scale, 1, 9999, 1), offset: num(offset, -9999, 9999, 0) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Custom" preview={preview} setPreview={setPreview} ok={ok}>
      <div className="custom-kernel" style={{ display: 'grid', gridTemplateColumns: 'repeat(5, 48px)', gap: 4, justifyContent: 'center' }}>
        {cells.map((c, i) => (
          <NumberBox key={i} value={c} width={48} onChange={(v) => setCells((old) => old.map((o, k) => (k === i ? v : o)))} />
        ))}
      </div>
      <Field label="Scale:">
        <NumberBox value={scale} width={64} onChange={setScale} />
      </Field>
      <Field label="Offset:">
        <NumberBox value={offset} width={64} onChange={setOffset} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Stylize > Tiles (protocol §5.11): square tiles shifted at random; the gaps
// show the background colour.
export function TilesDialog() {
  const [count, setCount] = useState(10)
  const [maxOffset, setMaxOffset] = useState(10)
  const [preview, setPreview] = useState(true)
  const background = useApp((s) => s.bg)
  const filter: FilterPreview = { kind: 'tiles', radius: 1, tileCount: count, maxOffset, background }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Tiles" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Number of Tiles:">
        <Slider value={count} min={1} max={99} format={(v) => `${v}`} onChange={setCount} width={220} />
      </Field>
      <Field label="Maximum Offset:">
        <Slider value={maxOffset} min={1} max={99} format={(v) => `${v}%`} onChange={setMaxOffset} width={220} />
      </Field>
      <span className="muted">Fill Empty Area With: Background Color</span>
    </FilterDialog>
  )
}

// Filter > Stylize > Trace Contour (protocol §5.11): thin lines where each channel
// crosses Level, on the Lower or Upper side.
export function TraceContourDialog() {
  const [level, setLevel] = useState(128)
  const [edge, setEdge] = useState<'lower' | 'upper'>('lower')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'trace_contour', radius: 1, threshold: level, edge }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Trace Contour" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Level:">
        <Slider value={level} min={0} max={255} format={(v) => `${v}`} onChange={setLevel} width={240} />
      </Field>
      <span className="muted">Edge</span>
      <Check label="Lower" checked={edge === 'lower'} onChange={() => setEdge('lower')} />
      <Check label="Upper" checked={edge === 'upper'} onChange={() => setEdge('upper')} />
    </FilterDialog>
  )
}

// Filter > Stylize > Wind (protocol §5.11): bright pixels streak downwind.
export function WindDialog() {
  const [method, setMethod] = useState<'wind' | 'blast'>('wind')
  const [from, setFrom] = useState<'left' | 'right'>('right')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'wind', radius: 1, windMethod: method, windFrom: from }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Wind" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="muted">Method</span>
      <Check label="Wind" checked={method === 'wind'} onChange={() => setMethod('wind')} />
      <Check label="Blast" checked={method === 'blast'} onChange={() => setMethod('blast')} />
      <span className="muted">Direction</span>
      <Check label="From the Right" checked={from === 'right'} onChange={() => setFrom('right')} />
      <Check label="From the Left" checked={from === 'left'} onChange={() => setFrom('left')} />
    </FilterDialog>
  )
}

// Filter > Pixelate > Crystallize / Pointillize (protocol §5.11): cells of Cell Size;
// Pointillize paints the gaps between its dots with the background colour.
function CellFilterDialog({ kind, title, initial }: { kind: 'crystallize' | 'pointillize'; title: string; initial: number }) {
  const [cell, setCell] = useState(initial)
  const [preview, setPreview] = useState(true)
  const background = useApp((s) => s.bg)
  const filter: FilterPreview = { kind, radius: 1, cell, ...(kind === 'pointillize' ? { background } : {}) }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title={title} preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Cell Size:">
        <Slider value={cell} min={3} max={300} format={(v) => `${v}`} onChange={setCell} width={240} />
      </Field>
    </FilterDialog>
  )
}

export function CrystallizeDialog() {
  return <CellFilterDialog kind="crystallize" title="Crystallize" initial={10} />
}

export function PointillizeDialog() {
  return <CellFilterDialog kind="pointillize" title="Pointillize" initial={8} />
}

// Filter > Distort > Wave (protocol §5.11): one generator, the same wave on both axes;
// edge pixels repeat.
export function WaveDialog() {
  const [wavelength, setWavelength] = useState(40)
  const [amplitude, setAmplitude] = useState(10)
  const [type, setType] = useState<'sine' | 'triangle' | 'square'>('sine')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'wave', radius: 1, wavelength, amplitude, waveType: type }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Wave" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Wavelength:">
        <Slider value={wavelength} min={1} max={999} format={(v) => `${v} px`} onChange={setWavelength} width={240} />
      </Field>
      <Field label="Amplitude:">
        <Slider value={amplitude} min={0} max={999} format={(v) => `${v} px`} onChange={setAmplitude} width={240} />
      </Field>
      <span className="muted">Type</span>
      <Check label="Sine" checked={type === 'sine'} onChange={() => setType('sine')} />
      <Check label="Triangle" checked={type === 'triangle'} onChange={() => setType('triangle')} />
      <Check label="Square" checked={type === 'square'} onChange={() => setType('square')} />
    </FilterDialog>
  )
}

const ZIGZAG_STYLES = [
  { id: 'around_center', label: 'Around Center' },
  { id: 'out_from_center', label: 'Out From Center' },
  { id: 'pond_ripples', label: 'Pond Ripples' },
] as const

// Filter > Distort > ZigZag (protocol §5.11): ripples from the centre of the selection
// (or canvas), fading to its inscribed ellipse.
export function ZigZagDialog() {
  const [amount, setAmount] = useState(10)
  const [ridges, setRidges] = useState(5)
  const [style, setStyle] = useState<'around_center' | 'out_from_center' | 'pond_ripples'>('pond_ripples')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'zigzag', radius: 1, amount: amount / 100, ridges, zigStyle: style }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="ZigZag" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={amount} min={-100} max={100} format={(v) => `${v}`} onChange={setAmount} width={240} />
      </Field>
      <Field label="Ridges:">
        <Slider value={ridges} min={0} max={20} format={(v) => `${v}`} onChange={setRidges} width={240} />
      </Field>
      <Field label="Style:">
        <Dropdown<'around_center' | 'out_from_center' | 'pond_ripples'> value={style} options={ZIGZAG_STYLES} width={150} onChange={setStyle} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Distort > Twirl (protocol §5.11): rotation that fades from Angle at the
// centre of the selection (or canvas) to none at its inscribed ellipse.
export function TwirlDialog() {
  const [angle, setAngle] = useState(50)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'twirl', radius: 1, angle }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Twirl" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Angle:">
        <Slider value={angle} min={-999} max={999} format={(v) => `${v}°`} onChange={setAngle} width={260} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Distort > Pinch / Spherize (protocol §5.11): Amount -100..100 %.
function AmountDistortDialog({ kind, title, initial }: { kind: 'pinch' | 'spherize'; title: string; initial: number }) {
  const [amount, setAmount] = useState(initial)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind, radius: 1, amount: amount / 100 }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title={title} preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={amount} min={-100} max={100} format={(v) => `${v}%`} onChange={setAmount} width={260} />
      </Field>
    </FilterDialog>
  )
}

export function PinchDialog() {
  return <AmountDistortDialog kind="pinch" title="Pinch" initial={50} />
}

export function SpherizeDialog() {
  return <AmountDistortDialog kind="spherize" title="Spherize" initial={100} />
}

// Filter > Distort > Polar Coordinates (protocol §5.11).
export function PolarDialog() {
  const [mode, setMode] = useState<'rect_to_polar' | 'polar_to_rect'>('rect_to_polar')
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'polar', radius: 1, mode }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Polar Coordinates" preview={preview} setPreview={setPreview} ok={ok}>
      <Check label="Rectangular to Polar" checked={mode === 'rect_to_polar'} onChange={() => setMode('rect_to_polar')} />
      <Check label="Polar to Rectangular" checked={mode === 'polar_to_rect'} onChange={() => setMode('polar_to_rect')} />
    </FilterDialog>
  )
}

const RIPPLE_SIZES: readonly { id: 'small' | 'medium' | 'large'; label: string; wavelength: number }[] = [
  { id: 'small', label: 'Small', wavelength: 8 },
  { id: 'medium', label: 'Medium', wavelength: 16 },
  { id: 'large', label: 'Large', wavelength: 32 },
]

// Filter > Distort > Ripple (protocol §5.11): Amount -200..200 % (the wave height as
// a share of a quarter wavelength; negative flips the phase), Size picks the wavelength.
export function RippleDialog() {
  const [amount, setAmount] = useState(100)
  const [size, setSize] = useState<'small' | 'medium' | 'large'>('medium')
  const [preview, setPreview] = useState(true)
  const wavelength = RIPPLE_SIZES.find((s) => s.id === size)!.wavelength
  const filter: FilterPreview = { kind: 'ripple', radius: 1, amount: amount / 100, wavelength }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <FilterDialog title="Ripple" preview={preview} setPreview={setPreview} ok={ok}>
      <Field label="Amount:">
        <Slider value={amount} min={-200} max={200} format={(v) => `${v}%`} onChange={setAmount} width={260} />
      </Field>
      <Field label="Size:">
        <Dropdown<'small' | 'medium' | 'large'> value={size} options={RIPPLE_SIZES} width={120} onChange={setSize} />
      </Field>
    </FilterDialog>
  )
}

// Filter > Noise > Add Noise (protocol §5.11): a fresh seed each time the dialog opens.
export function AddNoiseDialog() {
  const [amount, setAmount] = useState(12.5)
  const [gaussian, setGaussian] = useState(false)
  const [mono, setMono] = useState(false)
  const [seed] = useState(() => Math.floor(Math.random() * 2 ** 31))
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'add_noise', radius: 1, amount: amount / 100, distribution: gaussian ? 'gaussian' : 'uniform', monochromatic: mono, seed }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Add Noise</div>
        <div className="dialog-body column adjust">
          <Field label="Amount:">
            <Slider value={amount} min={0.1} max={400} step={0.1} format={(v) => `${v.toFixed(1)}%`} onChange={setAmount} width={220} />
          </Field>
          <span className="muted">Distribution</span>
          <Check label="Uniform" checked={!gaussian} onChange={() => setGaussian(false)} />
          <Check label="Gaussian" checked={gaussian} onChange={() => setGaussian(true)} />
          <Check label="Monochromatic" checked={mono} onChange={setMono} />
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function UnsharpMaskDialog() {
  const [amount, setAmount] = useState(100)
  const [text, setText] = useState('1.0')
  const [threshold, setThreshold] = useState(0)
  const [preview, setPreview] = useState(true)
  const filter: FilterPreview = { kind: 'unsharp_mask', radius: clampFloat(text, RADIUS_MIN, RADIUS_MAX, 1), amount: amount / 100, threshold }
  const ok = useFilterPreview(filter, preview)
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Unsharp Mask</div>
        <div className="dialog-body column adjust">
          <Field label="Amount:">
            <Slider value={amount} min={1} max={500} format={(v) => `${v}%`} onChange={setAmount} width={220} />
          </Field>
          <RadiusField text={text} onText={setText} fallback={1} />
          <Field label="Threshold:">
            <Slider value={threshold} min={0} max={255} format={(v) => `${v} levels`} onChange={setThreshold} width={220} />
          </Field>
        </div>
        <div className="dialog-actions">
          <Check label="Preview" checked={preview} onChange={setPreview} />
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

function CompatSection({ title, items }: { title: string; items: readonly string[] }) {
  if (items.length === 0) return null
  return (
    <div className="compat-section">
      <span className="muted">{title}</span>
      <ul className="compat-list">
        {items.map((item, i) => (
          <li key={i}>{item}</li>
        ))}
      </ul>
    </div>
  )
}

export function CompatDialog() {
  const compat = store.state.compat
  const ok = () => store.set({ dialog: null, compat: null })
  useEnter(ok)
  if (!compat) return null
  const { report } = compat
  const lead =
    compat.action === 'open'
      ? `“${compat.file}” uses features this editor does not support yet. It was opened with these changes:`
      : `Some parts of the document cannot be stored in “${compat.file}”:`
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">PSD Compatibility</div>
        <div className="dialog-body column">
          <span>{lead}</span>
          <CompatSection title="Changed" items={report.degraded} />
          <CompatSection title="Not kept" items={report.lost} />
          <CompatSection title="Kept" items={report.preserved} />
        </div>
        <div className="dialog-actions">
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function RecoverDialog() {
  const journals = store.state.journals
  const close = () => store.set({ dialog: null, journals: [] })
  const recover = () => {
    close()
    void recoverJournals(journals)
  }
  const discard = () => {
    close()
    void discardJournals(journals)
  }
  useEnter(recover)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Recover Documents</div>
        <div className="dialog-body column">
          <span>These documents were open when the editor last stopped. Recover them to their last saved step?</span>
          <ul className="compat-list">
            {journals.map((j) => (
              <li key={j.journal_id}>
                {j.name} · {j.width} × {j.height} · step {j.revision} · {new Date(j.time_ms).toLocaleString()}
                {j.recoverable ? '' : ' · cannot be recovered (written by an older version)'}
              </li>
            ))}
          </ul>
          <span className="muted">Undo history is not recovered.</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={discard}>Discard</button>
          <button className="primary" onPointerUp={recover}>
            Recover
          </button>
        </div>
      </div>
    </div>
  )
}

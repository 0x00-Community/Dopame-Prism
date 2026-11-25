import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useApp } from '../../state/store.ts'
import { addGuide, placeGuide, selectedGuide, applyGuideLayout, DEFAULT_GUIDE_LAYOUT, guideLayout, guidesOf, type GuideLayoutSpec } from '../../actions/guides.ts'
import { BLEND_MODES, type BlendMode } from '../../model/types.ts'
import { Check, Dropdown, Field, ImageCanvas, NumberField, Slider } from '../widgets/widgets.tsx'
import { patternThumb } from '../../model/patterns.ts'
import { useEnter, useCancel, close } from './frame.tsx'

export function FillDialog() {
  const [contents, setContents] = useState<'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern' | 'content'>('fg')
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
            <Dropdown<'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern' | 'content'>
              value={contents}
              options={[
                { id: 'fg', label: 'Foreground Color' },
                { id: 'bg', label: 'Background Color' },
                { id: 'content', label: 'Content-Aware' },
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
    if (committed.current) void chain.current.then(() => actions.cancelFade())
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

export function NewGuideDialog() {
  const [target] = useState(() => (store.state.dialog === 'editGuide' ? selectedGuide(store.doc) : null))
  const [axis, setAxis] = useState<'h' | 'v'>(target?.axis ?? 'h')
  const [v, setV] = useState(target?.pos ?? 0)
  const ok = () => {
    const doc = store.doc
    store.set({ dialog: null })
    if (doc && target) placeGuide(doc, target, { axis, pos: v })
    else if (doc) {
      addGuide(doc, axis, v)
      store.set({ showGuides: true, extras: true })
    }
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">{target ? 'Edit Guide' : 'New Guide'}</div>
        <div className="dialog-body column adjust">
          <span className="muted">Orientation</span>
          <Check label="Horizontal" checked={axis === 'h'} onChange={() => setAxis('h')} />
          <Check label="Vertical" checked={axis === 'v'} onChange={() => setAxis('v')} />
          <Field label="Position:">
            <NumberField className="num" value={v} min={-65536} max={65536} unit="px" live autoFocus onChange={setV} />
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

export function NewGuideLayoutDialog() {
  const [spec, setSpec] = useState<GuideLayoutSpec>(DEFAULT_GUIDE_LAYOUT)
  const [preview, setPreview] = useState(true)
  const doc = store.doc
  useEffect(() => {
    const show = preview && doc ? guideLayout(spec, doc.snapshot.width, doc.snapshot.height, guidesOf(doc)) : null
    store.set({ guidePreview: show, ...(show ? { showGuides: true, extras: true } : {}) })
  }, [spec, preview, doc])
  useEffect(() => () => store.set({ guidePreview: null }), [])
  const ok = () => {
    store.set({ dialog: null, guidePreview: null })
    if (doc) {
      applyGuideLayout(doc, spec)
      store.set({ showGuides: true, extras: true })
    }
  }
  useEnter(ok)
  const cols = spec.columns
  const rows = spec.rows
  const m = spec.margin
  const optional = (v: number | null) => v ?? 0
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">New Guide Layout</div>
        <div className="dialog-body guide-layout">
          <div className="rows">
            <Check label="Columns" checked={cols.on} onChange={(on) => setSpec({ ...spec, columns: { ...cols, on } })} />
            <Field label="Number:">
              <NumberField label="Columns" className="num" value={cols.count} min={1} max={100} disabled={!cols.on} onChange={(count) => setSpec({ ...spec, columns: { ...cols, count } })} />
            </Field>
            <Field label="Width:">
              <NumberField label="Column width" className="num" value={optional(cols.width)} min={0} max={65536} unit="px" disabled={!cols.on} onChange={(w) => setSpec({ ...spec, columns: { ...cols, width: w > 0 ? w : null } })} />
            </Field>
            <Field label="Gutter:">
              <NumberField label="Column gutter" className="num" value={cols.gutter} min={0} max={65536} unit="px" disabled={!cols.on} onChange={(gutter) => setSpec({ ...spec, columns: { ...cols, gutter } })} />
            </Field>
          </div>
          <div className="rows">
            <Check label="Rows" checked={rows.on} onChange={(on) => setSpec({ ...spec, rows: { ...rows, on } })} />
            <Field label="Number:">
              <NumberField label="Rows" className="num" value={rows.count} min={1} max={100} disabled={!rows.on} onChange={(count) => setSpec({ ...spec, rows: { ...rows, count } })} />
            </Field>
            <Field label="Height:">
              <NumberField label="Row height" className="num" value={optional(rows.height)} min={0} max={65536} unit="px" disabled={!rows.on} onChange={(h) => setSpec({ ...spec, rows: { ...rows, height: h > 0 ? h : null } })} />
            </Field>
            <Field label="Gutter:">
              <NumberField label="Row gutter" className="num" value={rows.gutter} min={0} max={65536} unit="px" disabled={!rows.on} onChange={(gutter) => setSpec({ ...spec, rows: { ...rows, gutter } })} />
            </Field>
          </div>
          <div className="guide-margins">
            <Check label="Margin" checked={m.on} onChange={(on) => setSpec({ ...spec, margin: { ...m, on } })} />
            <div className="guide-margin-row">
              {(['top', 'left', 'bottom', 'right'] as const).map((side) => (
                <label key={side} className="guide-margin">
                  <span className="muted">{`${side[0]!.toUpperCase()}${side.slice(1)}`}</span>
                  <NumberField label={`Margin ${side}`} className="num" value={m[side]} min={0} max={65536} unit="px" disabled={!m.on} onChange={(v) => setSpec({ ...spec, margin: { ...m, [side]: v } })} />
                </label>
              ))}
            </div>
          </div>
          <div className="guide-options">
            <Check label="Center Columns" checked={spec.center} onChange={(center) => setSpec({ ...spec, center })} />
            <Check label="Clear Existing Guides" checked={spec.clear} onChange={(clear) => setSpec({ ...spec, clear })} />
          </div>
          <div className="muted guide-hint">Width / Height 0 = divide the space evenly</div>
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

export function DefineShapeDialog() {
  const count = useApp((s) => s.userShapes.length)
  const [name, setName] = useState(`Shape ${count + 1}`)
  const valid = name.trim().length > 0
  const ok = () => {
    if (!valid) return
    close()
    actions.defineCustomShape(name.trim())
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Shape Name</div>
        <div className="dialog-body">
          <label className="dialog-form">
            <span>Name:</span>
            <input autoFocus aria-label="Name" value={name} onChange={(e) => setName(e.target.value)} onFocus={(e) => e.currentTarget.select()} />
          </label>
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

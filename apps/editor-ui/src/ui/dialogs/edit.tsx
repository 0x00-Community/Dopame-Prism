import { useEffect, useRef, useState } from 'react'
import * as actions from '../../core/actions.ts'
import { store, useApp } from '../../core/store.ts'
import { addGuide } from '../../core/guides.ts'
import { BLEND_MODES, type BlendMode } from '../../core/types.ts'
import { Check, Dropdown, Field, ImageCanvas, Slider } from '../widgets.tsx'
import { patternThumb } from '../../core/patterns.ts'
import { useEnter, useCancel, close } from './frame.tsx'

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

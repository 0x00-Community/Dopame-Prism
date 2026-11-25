import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { DUOTONE_PRESETS, DUOTONE_TINTS, DUOTONE_TYPES, LINEAR_CURVE, duotoneStops, type DuotoneInk } from '../../model/duotone.ts'
import { store, useDoc } from '../../state/store.ts'
import { openColorPicker } from '../widgets/pickerRequest.ts'
import { Popover } from '../widgets/popover.tsx'
import { Check, Dropdown, Field, NumberField } from '../widgets/widgets.tsx'
import { close, useCancel, useEnter } from './frame.tsx'

const EXTRA_INKS: readonly DuotoneInk[] = [
  { name: 'Black', color: [0, 0, 0], curve: LINEAR_CURVE },
  { name: 'Warm Brown', color: [173, 116, 62], curve: LINEAR_CURVE },
  { name: 'Orange', color: [232, 140, 46], curve: LINEAR_CURVE },
  { name: 'Yellow', color: [250, 222, 120], curve: LINEAR_CURVE },
]

const CUSTOM = 'Custom'

const sameInks = (a: readonly DuotoneInk[], b: readonly DuotoneInk[]) =>
  a.length === b.length &&
  a.every((x, i) => x.name === b[i]!.name && x.color.every((c, k) => c === b[i]!.color[k]) && x.curve.every((c, k) => Math.abs(c - b[i]!.curve[k]!) < 1e-3))

function curvePath(curve: readonly number[], size: number): string {
  return curve.map((v, i) => `${i ? 'L' : 'M'}${((DUOTONE_TINTS[i]! / 100) * size).toFixed(1)},${(size - (v / 100) * size).toFixed(1)}`).join(' ')
}

function CurveThumb({ curve }: { curve: readonly number[] }) {
  return (
    <svg className="duotone-curve-thumb" width={28} height={28} viewBox="0 0 28 28" aria-hidden>
      <path d={curvePath(curve, 28)} fill="none" stroke="currentColor" strokeWidth={1.2} />
    </svg>
  )
}

function CurveEditor({ ink, onChange }: { ink: DuotoneInk; onChange: (curve: number[]) => void }) {
  const set = (i: number, v: number) => onChange(ink.curve.map((c, k) => (k === i ? v : c)))
  return (
    <div className="duotone-curve">
      <span className="dialog-section">Duotone Curve: {ink.name || 'Ink'}</span>
      <div className="duotone-curve-body">
        <svg className="duotone-curve-graph" width={140} height={140} viewBox="0 0 140 140" aria-label="Ink curve">
          {[0.25, 0.5, 0.75].map((f) => (
            <g key={f}>
              <line x1={f * 140} y1={0} x2={f * 140} y2={140} />
              <line x1={0} y1={f * 140} x2={140} y2={f * 140} />
            </g>
          ))}
          <path d={curvePath(ink.curve, 140)} />
        </svg>
        <div className="duotone-curve-fields">
          {DUOTONE_TINTS.map((t, i) => (
            <label key={t} className="duotone-curve-field">
              <span>{t}:</span>
              <NumberField label={`${t}% tint`} value={ink.curve[i]!} min={0} max={100} step={0.1} width={48} live onChange={(v) => set(i, v)} />
              <span>%</span>
            </label>
          ))}
        </div>
      </div>
      <button onPointerUp={() => onChange([...LINEAR_CURVE])}>Reset</button>
    </div>
  )
}

function InkRow({ index, ink, onChange }: { index: number; ink: DuotoneInk; onChange: (ink: DuotoneInk) => void }) {
  const curveRef = useRef<HTMLButtonElement>(null)
  const [editing, setEditing] = useState(false)
  return (
    <div className="duotone-ink">
      <span className="duotone-ink-label">Ink {index + 1}:</span>
      <button ref={curveRef} className="duotone-curve-button" aria-label={`Ink ${index + 1} curve`} title="Edit the ink curve" onPointerUp={() => setEditing((v) => !v)}>
        <CurveThumb curve={ink.curve} />
      </button>
      <span
        className="duotone-swatch"
        role="button"
        aria-label={`Ink ${index + 1} color`}
        title="Click to pick the ink color"
        style={{ background: `rgb(${ink.color[0]},${ink.color[1]},${ink.color[2]})` }}
        onPointerUp={() => openColorPicker(`Ink ${index + 1} Color`, ink.color, (c) => onChange({ ...ink, color: [c[0], c[1], c[2]] }), true)}
      />
      <input className="duotone-name" aria-label={`Ink ${index + 1} name`} value={ink.name} onChange={(e) => onChange({ ...ink, name: e.target.value })} />
      {editing ? (
        <Popover anchor={curveRef} side="right" gap={8} onClose={() => setEditing(false)} className="duotone-curve-pop">
          <CurveEditor ink={ink} onChange={(curve) => onChange({ ...ink, curve })} />
        </Popover>
      ) : null}
    </div>
  )
}

export function DuotoneDialog() {
  const doc = useDoc()
  const current = doc?.snapshot.duotone?.inks
  const [inks, setInks] = useState<readonly DuotoneInk[]>(() => (current?.length ? current : DUOTONE_PRESETS[1]!.inks))
  const [preview, setPreview] = useState(true)
  const preset = DUOTONE_PRESETS.find((p) => sameInks(p.inks, inks))?.name ?? CUSTOM
  useEffect(() => {
    doc?.previewDuotone(preview ? duotoneStops(inks) : null)
  }, [doc, inks, preview])
  const committing = useRef(false)
  useEffect(
    () => () => {
      if (!committing.current) doc?.previewDuotone(null)
    },
    [doc],
  )
  const ok = () => {
    committing.current = true
    close()
    void actions.setDuotone(inks).finally(() => doc?.previewDuotone(null))
  }
  useEnter(() => {
    if (!store.state.picker) ok()
  })
  useCancel(close)
  const setType = (name: string) => {
    const count = DUOTONE_TYPES.indexOf(name as (typeof DUOTONE_TYPES)[number]) + 1
    setInks((prev) => (count <= prev.length ? prev.slice(0, count) : [...prev, ...EXTRA_INKS.slice(prev.length, count)]))
  }
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Duotone Options</div>
        <div className="dialog-body column adjust">
          <Field label="Preset:">
            <Dropdown<string>
              value={preset}
              options={[...DUOTONE_PRESETS.map((p) => ({ id: p.name, label: p.name })), ...(preset === CUSTOM ? [{ id: CUSTOM, label: CUSTOM }] : [])]}
              width={200}
              onChange={(name) => {
                const p = DUOTONE_PRESETS.find((x) => x.name === name)
                if (p) setInks(p.inks)
              }}
            />
          </Field>
          <Field label="Type:">
            <Dropdown<string> value={DUOTONE_TYPES[inks.length - 1]!} options={DUOTONE_TYPES.map((t) => ({ id: t, label: t }))} width={140} onChange={setType} />
          </Field>
          <div className="duotone-inks">
            {inks.map((ink, i) => (
              <InkRow key={i} index={i} ink={ink} onChange={(next) => setInks((prev) => prev.map((x, k) => (k === i ? next : x)))} />
            ))}
          </div>
          <div className="duotone-ramp" aria-label="Ink ramp" style={{ background: `linear-gradient(to right, ${duotoneStops(inks).map((s) => `rgb(${s.color.join(',')}) ${(s.at * 100).toFixed(1)}%`).join(', ')})` }} />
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

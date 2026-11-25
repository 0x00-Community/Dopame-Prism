import { Fragment } from 'react'
import { useSticky } from '../../hooks/sticky.ts'
import type { FilterPreview, HdrSetting, LensSetting, RawSetting } from '../../../model/types.ts'
import { Field, Slider } from '../../widgets/widgets.tsx'
import { close, useCancel, useEnter } from '../frame.tsx'
import { FilterDialog, useWorkerPreview } from './shared.tsx'

export function ShadowsHighlightsDialog() {
  const s = useSticky()
  const [shadowAmount, setShadowAmount] = s(35)
  const [shadowTone, setShadowTone] = s(50)
  const [shadowRadius, setShadowRadius] = s(30)
  const [highlightAmount, setHighlightAmount] = s(0)
  const [highlightTone, setHighlightTone] = s(50)
  const [highlightRadius, setHighlightRadius] = s(30)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = {
    kind: 'shadows_highlights',
    radius: 1,
    shadows: { amount: shadowAmount, tone: shadowTone, radius: shadowRadius },
    highlights: { amount: highlightAmount, tone: highlightTone, radius: highlightRadius },
  }
  const ok = useWorkerPreview(filter, preview)
  useEnter(ok)
  useCancel(close)
  const row = (label: string, value: number, max: number, unit: string, set: (v: number) => void) => (
    <Field label={label}>
      <Slider value={value} min={0} max={max} format={(v) => `${v}${unit}`} onChange={set} width={220} />
    </Field>
  )
  return (
    <FilterDialog title="Shadows/Highlights" preview={preview} setPreview={setPreview} ok={ok}>
      <span className="dialog-section">Shadows</span>
      {row('Amount:', shadowAmount, 100, '%', setShadowAmount)}
      {row('Tone:', shadowTone, 100, '%', setShadowTone)}
      {row('Radius:', shadowRadius, 250, ' px', setShadowRadius)}
      <span className="dialog-section">Highlights</span>
      {row('Amount:', highlightAmount, 100, '%', setHighlightAmount)}
      {row('Tone:', highlightTone, 100, '%', setHighlightTone)}
      {row('Radius:', highlightRadius, 250, ' px', setHighlightRadius)}
    </FilterDialog>
  )
}

const RAW_GROUPS: ReadonlyArray<{ title: string; rows: ReadonlyArray<{ key: RawSetting; label: string; min: number; max: number; step?: number }> }> = [
  {
    title: 'White Balance',
    rows: [
      { key: 'temperature', label: 'Temperature:', min: -100, max: 100 },
      { key: 'tint', label: 'Tint:', min: -100, max: 100 },
    ],
  },
  {
    title: 'Tone',
    rows: [
      { key: 'exposure', label: 'Exposure:', min: -5, max: 5, step: 0.05 },
      { key: 'contrast', label: 'Contrast:', min: -100, max: 100 },
      { key: 'highlights', label: 'Highlights:', min: -100, max: 100 },
      { key: 'shadows', label: 'Shadows:', min: -100, max: 100 },
      { key: 'whites', label: 'Whites:', min: -100, max: 100 },
      { key: 'blacks', label: 'Blacks:', min: -100, max: 100 },
    ],
  },
  {
    title: 'Presence',
    rows: [
      { key: 'clarity', label: 'Clarity:', min: -100, max: 100 },
      { key: 'vibrance', label: 'Vibrance:', min: -100, max: 100 },
      { key: 'saturation', label: 'Saturation:', min: -100, max: 100 },
    ],
  },
]

export function CameraRawDialog() {
  const s = useSticky()
  const [raw, setRaw] = s<Partial<Record<RawSetting, number>>>({})
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'camera_raw', radius: 1, raw }
  const ok = useWorkerPreview(filter, preview, Object.values(raw).some((v) => v !== 0), 250)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Camera Raw Filter" preview={preview} setPreview={setPreview} ok={ok}>
      {RAW_GROUPS.map((g) => (
        <Fragment key={g.title}>
          <span className="dialog-section">{g.title}</span>
          {g.rows.map((r) => (
            <Field key={r.key} label={r.label}>
              <Slider
                value={raw[r.key] ?? 0}
                min={r.min}
                max={r.max}
                step={r.step ?? 1}
                format={(v) => (r.key === 'exposure' ? `${v > 0 ? '+' : ''}${v.toFixed(2)}` : `${v > 0 ? '+' : ''}${v}`)}
                onChange={(v) => setRaw({ ...raw, [r.key]: v })}
                width={200}
              />
            </Field>
          ))}
        </Fragment>
      ))}
    </FilterDialog>
  )
}

interface HdrRow {
  readonly key: HdrSetting
  readonly label: string
  readonly min: number
  readonly max: number
  readonly step?: number
  readonly unit?: string
}

const HDR_GROUPS: ReadonlyArray<{ title: string; rows: readonly HdrRow[] }> = [
  {
    title: 'Edge Glow',
    rows: [
      { key: 'radius', label: 'Radius:', min: 1, max: 500, unit: ' px' },
      { key: 'strength', label: 'Strength:', min: 0.1, max: 4, step: 0.01 },
    ],
  },
  {
    title: 'Tone and Detail',
    rows: [
      { key: 'gamma', label: 'Gamma:', min: 0.1, max: 2, step: 0.01 },
      { key: 'exposure', label: 'Exposure:', min: -5, max: 5, step: 0.01 },
      { key: 'detail', label: 'Detail:', min: -100, max: 300, unit: '%' },
    ],
  },
  {
    title: 'Advanced',
    rows: [
      { key: 'shadow', label: 'Shadow:', min: -100, max: 100, unit: '%' },
      { key: 'highlight', label: 'Highlight:', min: -100, max: 100, unit: '%' },
      { key: 'vibrance', label: 'Vibrance:', min: -100, max: 100, unit: '%' },
      { key: 'saturation', label: 'Saturation:', min: -100, max: 100, unit: '%' },
    ],
  },
]

const HDR_DEFAULTS: Record<HdrSetting, number> = {
  radius: 16,
  strength: 0.52,
  gamma: 1,
  exposure: 0,
  detail: 30,
  shadow: 0,
  highlight: 0,
  vibrance: 0,
  saturation: 20,
}

export function HdrToningDialog() {
  const s = useSticky()
  const [hdr, setHdr] = s<Record<HdrSetting, number>>(HDR_DEFAULTS)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'hdr_toning', radius: 1, hdr }
  const ok = useWorkerPreview(filter, preview, true, 300)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="HDR Toning" preview={preview} setPreview={setPreview} ok={ok}>
      {HDR_GROUPS.map((g) => (
        <Fragment key={g.title}>
          <span className="dialog-section">{g.title}</span>
          {g.rows.map((r) => (
            <Field key={r.key} label={r.label}>
              <Slider
                value={hdr[r.key]}
                min={r.min}
                max={r.max}
                step={r.step ?? 1}
                format={(v) => `${r.step ? v.toFixed(2) : v}${r.unit ?? ''}`}
                onChange={(v) => setHdr({ ...hdr, [r.key]: v })}
                width={200}
              />
            </Field>
          ))}
        </Fragment>
      ))}
    </FilterDialog>
  )
}

interface LensRow {
  readonly key: LensSetting
  readonly label: string
  readonly min: number
  readonly max: number
  readonly unit?: string
}

const LENS_GROUPS: ReadonlyArray<{ title: string; rows: readonly LensRow[] }> = [
  { title: 'Geometric Distortion', rows: [{ key: 'distortion', label: 'Remove Distortion:', min: -100, max: 100 }] },
  {
    title: 'Chromatic Aberration',
    rows: [
      { key: 'red_cyan', label: 'Fix Red/Cyan Fringe:', min: -100, max: 100 },
      { key: 'blue_yellow', label: 'Fix Blue/Yellow Fringe:', min: -100, max: 100 },
    ],
  },
  {
    title: 'Vignette',
    rows: [
      { key: 'vignette', label: 'Amount:', min: -100, max: 100 },
      { key: 'midpoint', label: 'Midpoint:', min: 0, max: 100 },
    ],
  },
  {
    title: 'Transform',
    rows: [
      { key: 'angle', label: 'Angle:', min: -180, max: 180, unit: '°' },
      { key: 'scale', label: 'Scale:', min: 50, max: 150, unit: '%' },
    ],
  },
]

const LENS_DEFAULTS: Record<LensSetting, number> = { distortion: 0, red_cyan: 0, blue_yellow: 0, vignette: 0, midpoint: 50, scale: 100, angle: 0 }

export function LensCorrectionDialog() {
  const s = useSticky()
  const [lens, setLens] = s<Record<LensSetting, number>>(LENS_DEFAULTS)
  const [preview, setPreview] = s(true)
  const filter: FilterPreview = { kind: 'lens_correction', radius: 1, lens }
  const changed = (Object.keys(LENS_DEFAULTS) as LensSetting[]).some((k) => lens[k] !== LENS_DEFAULTS[k])
  const ok = useWorkerPreview(filter, preview, changed, 250)
  useEnter(ok)
  useCancel(close)
  return (
    <FilterDialog title="Lens Correction" preview={preview} setPreview={setPreview} ok={ok}>
      {LENS_GROUPS.map((g) => (
        <Fragment key={g.title}>
          <span className="dialog-section">{g.title}</span>
          {g.rows.map((r) => (
            <Field key={r.key} label={r.label}>
              <Slider
                value={lens[r.key]}
                min={r.min}
                max={r.max}
                format={(v) => `${v}${r.unit ?? ''}`}
                onChange={(v) => setLens({ ...lens, [r.key]: v })}
                width={200}
              />
            </Field>
          ))}
        </Fragment>
      ))}
    </FilterDialog>
  )
}

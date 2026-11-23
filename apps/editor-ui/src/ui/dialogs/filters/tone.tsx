import { Fragment, useEffect, useRef } from 'react'
import * as actions from '../../../core/actions.ts'
import { useSticky } from '../../../core/sticky.ts'
import type { FilterPreview, RawSetting } from '../../../core/types.ts'
import { Field, Slider } from '../../widgets.tsx'
import { close, useCancel, useEnter } from '../frame.tsx'
import { FilterDialog } from './shared.tsx'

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
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewWorkerFilter(preview ? filter : null), 200)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [JSON.stringify(filter), preview])
  useEffect(
    () => () => {
      if (!done.current) void actions.previewWorkerFilter(null)
    },
    [],
  )
  const ok = () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
    void actions.finishWorkerFilter(filter)
    close()
  }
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
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    const any = Object.values(raw).some((v) => v !== 0)
    timer.current = setTimeout(() => void actions.previewWorkerFilter(preview && any ? filter : null), 250)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [JSON.stringify(raw), preview])
  useEffect(
    () => () => {
      if (!done.current) void actions.previewWorkerFilter(null)
    },
    [],
  )
  const ok = () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
    if (Object.values(raw).some((v) => v !== 0)) void actions.finishWorkerFilter(filter)
    else void actions.previewWorkerFilter(null)
    close()
  }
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

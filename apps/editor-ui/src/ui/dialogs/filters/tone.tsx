import { useEffect, useRef } from 'react'
import * as actions from '../../../core/actions.ts'
import { useSticky } from '../../../core/sticky.ts'
import type { FilterPreview } from '../../../core/types.ts'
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

import { useEffect, useRef, type ReactNode } from 'react'
import * as actions from '../../../actions/index.ts'
import type { FilterPreview } from '../../../model/types.ts'
import { Check, Field, NumberField, Slider } from '../../widgets/widgets.tsx'
import { close } from '../frame.tsx'

export const RADIUS_MIN = 0.1
export const RADIUS_MAX = 250
const RADIUS_TICKS = 1000

function radiusOf(tick: number): number {
  return Math.round(RADIUS_MIN * (RADIUS_MAX / RADIUS_MIN) ** (tick / RADIUS_TICKS) * 10) / 10
}

function tickOf(radius: number): number {
  return Math.round((RADIUS_TICKS * Math.log(radius / RADIUS_MIN)) / Math.log(RADIUS_MAX / RADIUS_MIN))
}

export function clampFloat(text: string, min: number, max: number, fallback: number): number {
  const v = parseFloat(text)
  return Number.isFinite(v) ? Math.min(max, Math.max(min, v)) : fallback
}

export function useFilterPreview(filter: FilterPreview, preview: boolean): () => void {
  const applied = useRef(false)
  useEffect(() => {
    actions.previewFilter(preview ? filter : null)
  }, [JSON.stringify(filter), preview])
  useEffect(
    () => () => {
      if (applied.current) return
      actions.previewFilter(null)
      actions.cancelFilterEdit()
    },
    [],
  )
  return () => {
    applied.current = true
    actions.applyFilter(filter)
    close()
  }
}

export function useWorkerPreview(filter: FilterPreview, preview: boolean, active = true, delay = 200): () => void {
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null)
  const done = useRef(false)
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current)
    timer.current = setTimeout(() => void actions.previewWorkerFilter(preview && active ? filter : null), delay)
    return () => {
      if (timer.current) clearTimeout(timer.current)
    }
  }, [JSON.stringify(filter), preview, active])
  useEffect(
    () => () => {
      if (done.current) return
      void actions.previewWorkerFilter(null)
      actions.cancelFilterEdit()
    },
    [],
  )
  return () => {
    if (timer.current) clearTimeout(timer.current)
    done.current = true
    if (active) void actions.finishWorkerFilter(filter)
    else void actions.previewWorkerFilter(null)
    close()
  }
}

export function RadiusField({ text, onText, fallback }: { text: string; onText: (v: string) => void; fallback: number }) {
  const radius = clampFloat(text, RADIUS_MIN, RADIUS_MAX, fallback)
  return (
    <>
      <Field label="Radius:">
        <NumberField className="" width={64} value={radius} min={RADIUS_MIN} max={RADIUS_MAX} step={0.1} live onChange={(v) => onText(String(v))} />
        <span className="field-unit">Pixels</span>
      </Field>
      <Slider value={tickOf(radius)} min={0} max={RADIUS_TICKS} onChange={(t) => onText(String(radiusOf(t)))} width={260} />
    </>
  )
}

export function FilterDialog({ title, preview, setPreview, ok, children }: { title: string; preview: boolean; setPreview: (v: boolean) => void; ok: () => void; children: ReactNode }) {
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

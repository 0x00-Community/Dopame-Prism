import { useRef, useState } from 'react'
import type * as actions from '../../actions/index.ts'
import { autoClip, levelsParams, levelsRecord, TONE_CHANNELS, type LevelsRecord } from '../../model/adjustments.ts'
import type { Adjustment } from '../../model/types.ts'
import { Dropdown, NumberField } from './widgets.tsx'
import { dragSession } from './drag.ts'
import { CHANNEL_INK, Histogram, PickerTools, TONE_TARGETS, binsOf, lumaOf, type AdjustControlsProps, type Rgb3, type ToneTarget } from './adjustShared.tsx'

function TriangleSlider({
  values,
  onDrag,
  onEnd,
  gradient,
}: {
  values: readonly number[]
  onDrag: (index: number, value: number) => void
  onEnd: () => void
  gradient?: boolean
}) {
  const ref = useRef<HTMLDivElement>(null)
  const shades = values.length === 3 ? ['black', 'gray', 'white'] : ['black', 'white']
  return (
    <div className={gradient ? 'tri-slider gradient' : 'tri-slider'} ref={ref}>
      {values.map((v, i) => (
        <span
          key={i}
          className={`tri ${shades[i]}`}
          style={{ left: `${(v / 255) * 100}%` }}
          onPointerDown={(e) => {
            e.preventDefault()
            const box = ref.current!.getBoundingClientRect()
            const at = (x: number) => Math.round(Math.min(255, Math.max(0, ((x - box.left) / box.width) * 255)))
            dragSession(
              (ev) => onDrag(i, at(ev.clientX)),
              () => onEnd(),
            )
          }}
        />
      ))}
    </div>
  )
}

export function LevelsControls({ adj, onChange, onCommit, bins }: AdjustControlsProps) {
  const [target, setTarget] = useState<ToneTarget>('rgb')
  const channel = target === 'rgb' ? null : target
  const latest = useRef(adj)
  latest.current = adj
  const emitParams = (params: Record<string, number>, commit: boolean) => {
    const next: Adjustment = { kind: 'levels', params }
    latest.current = next
    onChange(next)
    if (commit) onCommit?.(next)
  }
  const current = () => levelsRecord(latest.current.params, channel)
  const update = (rec: LevelsRecord, commit = false) =>
    emitParams(levelsParams(latest.current.params, channel, { ...rec, in_white: Math.max(rec.in_black + 2, rec.in_white) }), commit)
  const commit = () => onCommit?.(latest.current)
  const rec = levelsRecord(adj.params, channel)
  const mid = rec.in_black + (rec.in_white - rec.in_black) * Math.pow(0.5, rec.gamma)
  const dragInput = (i: number, v: number) => {
    const t = current()
    if (i === 0) update({ ...t, in_black: Math.min(v, t.in_white - 2) })
    else if (i === 2) update({ ...t, in_white: Math.max(v, t.in_black + 2) })
    else {
      const ratio = Math.min(0.99, Math.max(0.01, (v - t.in_black) / Math.max(1, t.in_white - t.in_black)))
      update({ ...t, gamma: Math.round(Math.min(9.99, Math.max(0.1, Math.log(ratio) / Math.log(0.5))) * 100) / 100 })
    }
  }
  const dragOutput = (i: number, v: number) => update(i === 0 ? { ...current(), out_black: v } : { ...current(), out_white: v })
  const box = (key: keyof LevelsRecord, min: number, max: number, step = 1) => (
    <NumberField key={`${target}-${key}`} className="" value={rec[key]} min={min} max={max} step={step} live scrub={false} onChange={(v) => update({ ...current(), [key]: v })} onCommit={commit} />
  )
  const auto = () => {
    if (!bins) return
    let params: Record<string, number> = { ...latest.current.params }
    for (const ch of TONE_CHANNELS) {
      const [lo, hi] = autoClip(ch === 'red' ? bins.r : ch === 'green' ? bins.g : bins.b)
      const r = levelsRecord(params, ch)
      params = levelsParams(params, ch, { ...r, in_black: Math.min(lo, 253), in_white: Math.max(hi, Math.min(lo, 253) + 2) })
    }
    emitParams(params, true)
  }
  const pick = (mode: actions.AdjustPick, rgb: Rgb3) => {
    let params: Record<string, number> = { ...latest.current.params }
    const grey = lumaOf(rgb)
    TONE_CHANNELS.forEach((ch, i) => {
      const r = levelsRecord(params, ch)
      const v = rgb[i]!
      let next = r
      if (mode === 'black') next = { ...r, in_black: Math.max(0, Math.min(v, r.in_white - 2)) }
      else if (mode === 'white') next = { ...r, in_white: Math.min(255, Math.max(v, r.in_black + 2)) }
      else {
        const x = Math.min(0.99, Math.max(0.01, (v - r.in_black) / (r.in_white - r.in_black)))
        const y = Math.min(0.99, Math.max(0.01, (grey - r.out_black) / Math.max(1, r.out_white - r.out_black)))
        next = { ...r, gamma: Math.round(Math.min(9.99, Math.max(0.1, Math.log(x) / Math.log(y))) * 100) / 100 }
      }
      params = levelsParams(params, ch, next)
    })
    emitParams(params, true)
  }
  return (
    <>
      <div className="tone-channel">
        <span>Channel:</span>
        <Dropdown<ToneTarget> value={target} options={TONE_TARGETS} width={110} onChange={setTarget} />
        <button title="Enhance per-channel contrast" disabled={!bins} onPointerUp={auto}>
          Auto
        </button>
      </div>
      <span className="muted">Input Levels:</span>
      <Histogram bins={binsOf(bins, target)} marks={[rec.in_black, mid, rec.in_white]} {...(channel ? { fill: CHANNEL_INK[channel] } : {})} />
      <TriangleSlider values={[rec.in_black, mid, rec.in_white]} onDrag={dragInput} onEnd={commit} />
      <div className="levels-row">
        {box('in_black', 0, 253)}
        {box('gamma', 0.1, 9.99, 0.01)}
        {box('in_white', 2, 255)}
      </div>
      <span className="muted">Output Levels:</span>
      <TriangleSlider values={[rec.out_black, rec.out_white]} onDrag={dragOutput} onEnd={commit} gradient />
      <div className="levels-row">
        {box('out_black', 0, 255)}
        {box('out_white', 0, 255)}
      </div>
      <PickerTools onPick={pick} />
    </>
  )
}

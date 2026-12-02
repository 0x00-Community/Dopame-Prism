import { useState } from 'react'
import { TINT_DEFAULT } from '../../model/adjustments.ts'
import { hsvToRgb, rgbToHsv } from '../../model/color.ts'
import { flip, gradientSwatch, resolveGradient } from '../../model/gradient.ts'
import { useApp } from '../../state/store.ts'
import type { Adjustment, WireColorStop } from '../../model/types.ts'
import { GradientEditor } from '../dialogs/edit/gradientEditor.tsx'
import { Check, Dropdown, Field, ImageCanvas, Slider } from './widgets.tsx'
import { SliderField, hex, type AdjustControlsProps } from './adjustShared.tsx'

export function BlackWhiteControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const p = adj.params
  const tint = (p.tint ?? 0) !== 0
  const rgb: [number, number, number] = [p.tint_r ?? TINT_DEFAULT[0], p.tint_g ?? TINT_DEFAULT[1], p.tint_b ?? TINT_DEFAULT[2]]
  const [h, s, v] = rgbToHsv(rgb)
  const set = (patch: Record<string, number>, commit: boolean) => {
    const next: Adjustment = { ...adj, params: { ...p, ...patch } }
    onChange(next)
    if (commit) onCommit?.(next)
  }
  const color = (hue: number, sat: number, commit: boolean) => {
    const c = hsvToRgb(hue, sat / 100, v > 0 ? v : TINT_DEFAULT[0] / 255)
    set({ tint_r: c[0], tint_g: c[1], tint_b: c[2] }, commit)
  }
  return (
    <>
      <SliderField {...props} label="Reds:" name="reds" min={-200} max={300} fallback={40} />
      <SliderField {...props} label="Yellows:" name="yellows" min={-200} max={300} fallback={60} />
      <SliderField {...props} label="Greens:" name="greens" min={-200} max={300} fallback={40} />
      <SliderField {...props} label="Cyans:" name="cyans" min={-200} max={300} fallback={60} />
      <SliderField {...props} label="Blues:" name="blues" min={-200} max={300} fallback={20} />
      <SliderField {...props} label="Magentas:" name="magentas" min={-200} max={300} fallback={80} />
      <Field label="">
        <Check label="Tint" checked={tint} onChange={(on) => set(on ? { tint: 1, tint_r: rgb[0], tint_g: rgb[1], tint_b: rgb[2] } : { tint: 0 }, true)} />
        <span className="color-chip" style={{ background: tint ? hex(rgb[0], rgb[1], rgb[2]) : 'transparent' }} />
      </Field>
      {tint ? (
        <>
          <Field label="Hue:">
            <Slider value={Math.round(h)} min={0} max={360} format={(x) => x.toFixed(0)} onChange={(x) => color(x, s * 100, false)} onCommit={(x) => color(x, s * 100, true)} width={props.width ?? 220} />
          </Field>
          <Field label="Saturation:">
            <Slider value={Math.round(s * 100)} min={0} max={100} format={(x) => x.toFixed(0)} onChange={(x) => color(h, x, false)} onCommit={(x) => color(h, x, true)} width={props.width ?? 220} />
          </Field>
        </>
      ) : null}
    </>
  )
}

const TONES = [
  { id: 'shadow', label: 'Shadows' },
  { id: 'mid', label: 'Midtones' },
  { id: 'high', label: 'Highlights' },
] as const

export function ColorBalanceControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const [tone, setTone] = useState<(typeof TONES)[number]['id']>('mid')
  const preserve = (adj.params.preserve ?? 1) !== 0
  const toggle = (on: boolean) => {
    const next = { ...adj, params: { ...adj.params, preserve: on ? 1 : 0 } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <div className="tone-balance">
        <span className="muted">Tone:</span>
        {TONES.map((t) => (
          <span key={t.id} className={tone === t.id ? 'radio on' : 'radio'} onPointerUp={() => setTone(t.id)}>
            <span className="radio-dot" />
            {t.label}
          </span>
        ))}
      </div>
      <SliderField {...props} label="Cyan / Red:" name={`${tone}_r`} min={-100} max={100} />
      <SliderField {...props} label="Magenta / Green:" name={`${tone}_g`} min={-100} max={100} />
      <SliderField {...props} label="Yellow / Blue:" name={`${tone}_b`} min={-100} max={100} />
      <Check label="Preserve Luminosity" checked={preserve} onChange={toggle} />
    </>
  )
}

const PHOTO_FILTERS: ReadonlyArray<readonly [string, number, number, number]> = [
  ['Warming Filter (85)', 236, 138, 0],
  ['Warming Filter (LBA)', 250, 150, 0],
  ['Warming Filter (81)', 235, 177, 19],
  ['Cooling Filter (80)', 0, 109, 255],
  ['Cooling Filter (LBB)', 0, 181, 255],
  ['Cooling Filter (82)', 0, 181, 255],
  ['Red', 234, 26, 26],
  ['Orange', 243, 132, 23],
  ['Yellow', 249, 227, 28],
  ['Green', 25, 201, 25],
  ['Cyan', 29, 203, 234],
  ['Blue', 29, 53, 234],
  ['Violet', 155, 29, 234],
  ['Magenta', 227, 24, 227],
  ['Sepia', 172, 122, 51],
  ['Deep Red', 255, 0, 0],
  ['Deep Blue', 0, 34, 205],
  ['Deep Emerald', 0, 140, 0],
  ['Deep Yellow', 255, 213, 0],
  ['Underwater', 0, 194, 177],
]

export function PhotoFilterControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const p = adj.params
  const rgb = [p.filter_r ?? 236, p.filter_g ?? 138, p.filter_b ?? 0] as const
  const current = PHOTO_FILTERS.find(([, r, g, b]) => r === rgb[0] && g === rgb[1] && b === rgb[2])?.[0] ?? 'Custom'
  const set = (patch: Record<string, number>) => {
    const next = { ...adj, params: { ...p, ...patch } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <Field label="Filter:">
        <Dropdown<string>
          value={current}
          options={[...PHOTO_FILTERS.map(([name]) => ({ id: name, label: name })), ...(current === 'Custom' ? [{ id: 'Custom', label: 'Custom' }] : [])]}
          width={190}
          onChange={(name) => {
            const f = PHOTO_FILTERS.find(([n]) => n === name)
            if (f) set({ filter_r: f[1], filter_g: f[2], filter_b: f[3] })
          }}
        />
        <span className="color-chip" style={{ background: hex(rgb[0], rgb[1], rgb[2]) }} />
      </Field>
      <SliderField {...props} label="Density:" name="density" min={1} max={100} fallback={25} />
      <Check label="Preserve Luminosity" checked={(p.preserve ?? 1) !== 0} onChange={(on) => set({ preserve: on ? 1 : 0 })} />
    </>
  )
}

const OUTPUTS = [
  { id: 'red', label: 'Red' },
  { id: 'green', label: 'Green' },
  { id: 'blue', label: 'Blue' },
] as const

export function ChannelMixerControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const [output, setOutput] = useState<'red' | 'green' | 'blue'>('red')
  const mono = (adj.params.monochrome ?? 0) !== 0
  const row = mono ? 'red' : output
  const total = ['r', 'g', 'b'].reduce((sum, c) => sum + (adj.params[`${row}_${c}`] ?? (row[0] === c ? 100 : 0)), 0)
  const toggle = (on: boolean) => {
    const next = { ...adj, params: { ...adj.params, monochrome: on ? 1 : 0, ...(on ? { red_r: 40, red_g: 40, red_b: 20, red_c: 0 } : {}) } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <Field label="Output Channel:">
        {mono ? <span className="field-static">Gray</span> : <Dropdown<'red' | 'green' | 'blue'> value={output} options={OUTPUTS} width={120} onChange={setOutput} />}
      </Field>
      <Check label="Monochrome" checked={mono} onChange={toggle} />
      <SliderField {...props} key={`${row}_r`} label="Red:" name={`${row}_r`} min={-200} max={200} fallback={row === 'red' ? 100 : 0} />
      <SliderField {...props} key={`${row}_g`} label="Green:" name={`${row}_g`} min={-200} max={200} fallback={row === 'green' ? 100 : 0} />
      <SliderField {...props} key={`${row}_b`} label="Blue:" name={`${row}_b`} min={-200} max={200} fallback={row === 'blue' ? 100 : 0} />
      <span className={total === 100 ? 'muted' : 'warning-text'}>Total: {total > 0 ? '+' : ''}{total}%</span>
      <SliderField {...props} key={`${row}_c`} label="Constant:" name={`${row}_c`} min={-200} max={200} />
    </>
  )
}

const SELECTIVE_COLORS = [
  { id: 'reds', label: 'Reds' },
  { id: 'yellows', label: 'Yellows' },
  { id: 'greens', label: 'Greens' },
  { id: 'cyans', label: 'Cyans' },
  { id: 'blues', label: 'Blues' },
  { id: 'magentas', label: 'Magentas' },
  { id: 'whites', label: 'Whites' },
  { id: 'neutrals', label: 'Neutrals' },
  { id: 'blacks', label: 'Blacks' },
] as const

type SelectiveRange = (typeof SELECTIVE_COLORS)[number]['id']

export function SelectiveColorControls(props: AdjustControlsProps) {
  const { adj, onChange, onCommit } = props
  const [range, setRange] = useState<SelectiveRange>('reds')
  const relative = (adj.params.relative ?? 1) !== 0
  const method = (on: boolean) => {
    const next = { ...adj, params: { ...adj.params, relative: on ? 1 : 0 } }
    onChange(next)
    onCommit?.(next)
  }
  return (
    <>
      <Field label="Colors:">
        <Dropdown<SelectiveRange> value={range} options={SELECTIVE_COLORS} width={130} onChange={setRange} />
      </Field>
      <SliderField {...props} key={`${range}_c`} label="Cyan:" name={`${range}_c`} min={-100} max={100} />
      <SliderField {...props} key={`${range}_m`} label="Magenta:" name={`${range}_m`} min={-100} max={100} />
      <SliderField {...props} key={`${range}_y`} label="Yellow:" name={`${range}_y`} min={-100} max={100} />
      <SliderField {...props} key={`${range}_k`} label="Black:" name={`${range}_k`} min={-100} max={100} />
      <span className="muted">Method</span>
      <Check label="Relative" checked={relative} onChange={() => method(true)} />
      <Check label="Absolute" checked={!relative} onChange={() => method(false)} />
    </>
  )
}

const OPAQUE_STOPS = [
  { at: 0, mid: 0.5, opacity: 1 },
  { at: 1, mid: 0.5, opacity: 1 },
]

export function GradientMapControls({ adj, onChange, onCommit }: AdjustControlsProps) {
  const [reversed, setReversed] = useState(false)
  const [editing, setEditing] = useState(false)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const p = adj.params
  const stops: readonly WireColorStop[] = adj.stops ?? [
    { at: 0, mid: 0.5, color: [p.from_r ?? 0, p.from_g ?? 0, p.from_b ?? 0] },
    { at: 1, mid: 0.5, color: [p.to_r ?? 255, p.to_g ?? 255, p.to_b ?? 255] },
  ]
  const apply = (next: readonly WireColorStop[]) => {
    const first = next[0]!.color
    const last = next[next.length - 1]!.color
    const plain = next.length === 2 && next[0]!.at === 0 && next[1]!.at === 1 && next[0]!.mid === 0.5
    const params = { ...p, from_r: first[0], from_g: first[1], from_b: first[2], to_r: last[0], to_g: last[1], to_b: last[2] }
    const out: Adjustment = plain ? { kind: adj.kind, params } : { kind: adj.kind, params, stops: next }
    onChange(out)
    onCommit?.(out)
  }
  return (
    <>
      <span className="muted">Gradient Used for Grayscale Mapping</span>
      <span className="gradient-map-bar" title="Click to edit the gradient" onPointerUp={() => setEditing(true)}>
        <ImageCanvas width={300} height={22} data={gradientSwatch(300, 22, { colors: stops, opacities: [] }, null)} />
      </span>
      <Check label="Dither" checked={false} disabled />
      <Check
        label="Reverse"
        checked={reversed}
        onChange={() => {
          setReversed(!reversed)
          apply(flip(stops))
        }}
      />
      {editing ? (
        <GradientEditor
          initial={{ name: 'Custom', colors: stops, opacities: OPAQUE_STOPS }}
          opacity={false}
          onCancel={() => setEditing(false)}
          onOk={(def) => {
            setEditing(false)
            apply(resolveGradient(def, false, fg, bg).colors)
          }}
        />
      ) : null}
    </>
  )
}

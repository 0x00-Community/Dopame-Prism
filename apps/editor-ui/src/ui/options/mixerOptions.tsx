import * as actions from '../../actions/index.ts'
import { store, useApp, type MixerSettings } from '../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../widgets/widgets.tsx'
import { BrushPicker } from './brushPicker.tsx'

const PRESETS: readonly { id: string; label: string; wet: number; load: number; mix: number }[] = [
  { id: 'dry', label: 'Dry', wet: 0, load: 0.5, mix: 0 },
  { id: 'dryLight', label: 'Dry, Light Load', wet: 0, load: 0.05, mix: 0 },
  { id: 'dryHeavy', label: 'Dry, Heavy Load', wet: 0, load: 1, mix: 0 },
  { id: 'moist', label: 'Moist', wet: 0.1, load: 0.5, mix: 0.5 },
  { id: 'moistLight', label: 'Moist, Light Mix', wet: 0.1, load: 0.5, mix: 0.2 },
  { id: 'moistHeavy', label: 'Moist, Heavy Mix', wet: 0.1, load: 0.5, mix: 0.8 },
  { id: 'wet', label: 'Wet', wet: 0.5, load: 0.5, mix: 0.5 },
  { id: 'wetLight', label: 'Wet, Light Mix', wet: 0.5, load: 0.5, mix: 0.2 },
  { id: 'wetHeavy', label: 'Wet, Heavy Mix', wet: 0.5, load: 0.5, mix: 0.8 },
  { id: 'veryWet', label: 'Very Wet', wet: 1, load: 0.5, mix: 0.5 },
  { id: 'veryWetLight', label: 'Very Wet, Light Mix', wet: 1, load: 0.5, mix: 0.2 },
  { id: 'veryWetHeavy', label: 'Very Wet, Heavy Mix', wet: 1, load: 0.5, mix: 0.8 },
]

function setMixer(patch: Partial<MixerSettings>): void {
  store.set((s) => ({ mixer: { ...s.mixer, ...patch } }))
}

export function MixerOptions() {
  const mixer = useApp((s) => s.mixer)
  const brush = useApp((s) => s.brush)
  const fg = useApp((s) => s.fg)
  const preset = PRESETS.find((p) => Math.abs(p.wet - mixer.wet) < 0.005 && Math.abs(p.load - mixer.load) < 0.005 && Math.abs(p.mix - mixer.mix) < 0.005)
  const pct = (label: string, value: number, min: number, apply: (v: number) => void) => (
    <Field label={label}>
      <Slider value={Math.round(value * 100)} min={min} max={100} format={(v) => `${v}%`} onChange={(v) => apply(v / 100)} width={70} />
    </Field>
  )
  return (
    <>
      <BrushPicker brush={brush} />
      <span className="options-divider" />
      <span className="mixer-load" title="Current brush load" style={{ background: `rgb(${fg[0]},${fg[1]},${fg[2]})` }} />
      <Check label="Load After Stroke" checked={mixer.loadEach} onChange={(loadEach) => setMixer({ loadEach })} />
      <Dropdown<string>
        value={preset?.id ?? 'custom'}
        options={[{ id: 'custom', label: 'Custom' }, ...PRESETS.map((p) => ({ id: p.id, label: p.label }))]}
        width={150}
        onChange={(id) => {
          const p = PRESETS.find((x) => x.id === id)
          if (p) setMixer({ wet: p.wet, load: p.load, mix: p.mix })
        }}
      />
      {pct('Wet:', mixer.wet, 0, (wet) => setMixer({ wet }))}
      {pct('Load:', mixer.load, 1, (load) => setMixer({ load }))}
      {pct('Mix:', mixer.mix, 0, (mix) => setMixer({ mix }))}
      {pct('Flow:', mixer.flow, 1, (flow) => setMixer({ flow }))}
      <Check label="Sample All Layers" checked={mixer.sampleAll} onChange={(sampleAll) => setMixer({ sampleAll })} />
      <Field label="Smoothing:">
        <Slider
          value={Math.round(brush.smoothing * 100)}
          min={0}
          max={100}
          format={(v) => `${v}%`}
          onChange={(v) => actions.adjustBrush({ smoothing: v / 100 })}
          width={60}
        />
      </Field>
    </>
  )
}

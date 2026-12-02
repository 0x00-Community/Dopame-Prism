import { useLayoutEffect } from 'react'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, Field, Slider } from '../../widgets/widgets.tsx'
import { HardnessField, SizeField, type ToolOptionsProps } from './common.tsx'

export function FocusOptions({ tool, onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const brush = useApp((s) => s.brush)
  const focus = useApp((s) => s.focus)
  if (tool !== 'blur' && tool !== 'sharpen' && tool !== 'smudge') return null
  return (
    <>
      <SizeField size={brush.size} />
      <HardnessField hardness={brush.hardness} />
      <span className="options-divider" />
      <Field label="Mode:">
        <span className="field-static">Normal</span>
      </Field>
      <Field label="Strength:">
        <Slider value={Math.round(focus[tool] * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ focus: { ...s.focus, [tool]: v / 100 } }))} width={90} />
      </Field>
      <Check label="Sample All Layers" checked={focus.sampleAll} onChange={(sampleAll) => store.set((s) => ({ focus: { ...s.focus, sampleAll } }))} />
      {tool === 'sharpen' ? <Check label="Protect Detail" checked={focus.protect} onChange={(protect) => store.set((s) => ({ focus: { ...s.focus, protect } }))} /> : null}
      {tool === 'smudge' ? <Check label="Finger Painting" checked={focus.finger} onChange={(finger) => store.set((s) => ({ focus: { ...s.focus, finger } }))} /> : null}
    </>
  )
}

export function ToneOptions({ tool, onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const brush = useApp((s) => s.brush)
  const tone = useApp((s) => s.tone)
  return (
    <>
      <SizeField size={brush.size} />
      <HardnessField hardness={brush.hardness} />
      <span className="options-divider" />
      {tool === 'sponge' ? (
        <>
          <Field label="Mode:">
            <Dropdown<'saturate' | 'desaturate'>
              value={tone.sponge}
              options={[
                { id: 'desaturate', label: 'Desaturate' },
                { id: 'saturate', label: 'Saturate' },
              ]}
              width={120}
              onChange={(sponge) => store.set((s) => ({ tone: { ...s.tone, sponge } }))}
            />
          </Field>
          <Field label="Flow:">
            <Slider value={Math.round(tone.spongeFlow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ tone: { ...s.tone, spongeFlow: v / 100 } }))} width={90} />
          </Field>
        </>
      ) : (
        <>
          <Field label="Range:">
            <Dropdown<'shadows' | 'midtones' | 'highlights'>
              value={tone.range}
              options={[
                { id: 'shadows', label: 'Shadows' },
                { id: 'midtones', label: 'Midtones' },
                { id: 'highlights', label: 'Highlights' },
              ]}
              width={120}
              onChange={(range) => store.set((s) => ({ tone: { ...s.tone, range } }))}
            />
          </Field>
          <Field label="Exposure:">
            <Slider value={Math.round(tone.exposure * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => store.set((s) => ({ tone: { ...s.tone, exposure: v / 100 } }))} width={90} />
          </Field>
        </>
      )}
    </>
  )
}

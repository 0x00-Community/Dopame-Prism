import { useLayoutEffect } from 'react'
import { GRADIENT_INTERPOLATIONS, GRADIENT_KINDS, gradientSwatch, twoStop, type GradientInterpolation, type GradientKind } from '../../../model/gradient.ts'
import { BLEND_MODES, type BlendMode } from '../../../model/types.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Dropdown, Field, ImageCanvas, Slider } from '../../widgets/widgets.tsx'
import { GradientPicker } from '../gradientPicker.tsx'
import type { ToolOptionsProps } from './common.tsx'

const KIND_ICONS: ReadonlyMap<GradientKind, Uint8ClampedArray> = new Map(GRADIENT_KINDS.map(([k]) => [k, gradientSwatch(18, 18, twoStop([0, 0, 0, 255], [255, 255, 255, 255]), k)]))

export function BucketOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const bucket = useApp((s) => s.bucket)
  const setBucket = (patch: Partial<typeof bucket>) => store.set((s) => ({ bucket: { ...s.bucket, ...patch } }))
  return (
    <>
      <Field label="Fill:">
        <span className="field-static">Foreground</span>
      </Field>
      <Field label="Mode:">
        <Dropdown<BlendMode> value={bucket.mode} options={BLEND_MODES} width={120} onChange={(mode) => setBucket({ mode })} />
      </Field>
      <Field label="Opacity:">
        <Slider value={Math.round(bucket.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setBucket({ opacity: v / 100 })} width={90} />
      </Field>
      <Field label="Tolerance:">
        <Slider value={bucket.tolerance} min={0} max={255} format={(v) => `${v}`} onChange={(v) => setBucket({ tolerance: v })} width={90} />
      </Field>
      <Check label="Anti-alias" checked={bucket.antialias} onChange={(antialias) => setBucket({ antialias })} />
      <Check label="Contiguous" checked={bucket.contiguous} onChange={(v) => setBucket({ contiguous: v })} />
      <Check label="All Layers" checked={bucket.allLayers} onChange={(v) => setBucket({ allLayers: v })} />
    </>
  )
}

export function GradientOptions({ onLayout }: ToolOptionsProps) {
  useLayoutEffect(onLayout)
  const gradient = useApp((s) => s.gradient)
  const setGradient = (patch: Partial<typeof gradient>) => store.set((s) => ({ gradient: { ...s.gradient, ...patch } }))
  return (
    <>
      <GradientPicker def={gradient.def} reverse={gradient.reverse} method={gradient.interpolation ?? 'perceptual'} onPick={(def) => setGradient({ def })} />
      <span className="gradient-kinds">
        {GRADIENT_KINDS.map(([k, label]) => (
          <span key={k} className={gradient.kind === k ? 'active' : ''} title={label} aria-label={label} onPointerUp={() => setGradient({ kind: k })}>
            <ImageCanvas width={18} height={18} data={KIND_ICONS.get(k) ?? null} />
          </span>
        ))}
      </span>
      <span className="options-divider" />
      <Field label="Mode:">
        <Dropdown<BlendMode> value={gradient.mode} options={BLEND_MODES} width={120} onChange={(mode) => setGradient({ mode })} />
      </Field>
      <Field label="Opacity:">
        <Slider value={Math.round(gradient.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => setGradient({ opacity: v / 100 })} width={90} />
      </Field>
      <Check label="Reverse" checked={gradient.reverse} onChange={(v) => setGradient({ reverse: v })} />
      <Check label="Dither" checked={gradient.dither} onChange={(dither) => setGradient({ dither })} />
      <Field label="Method:">
        <Dropdown<GradientInterpolation>
          value={gradient.interpolation ?? 'perceptual'}
          options={GRADIENT_INTERPOLATIONS}
          width={100}
          onChange={(interpolation) => setGradient({ interpolation })}
        />
      </Field>
    </>
  )
}

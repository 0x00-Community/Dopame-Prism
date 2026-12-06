import { useApp } from '../../../state/store.ts'
import type { EffectKey } from '../../../model/styles.ts'
import { BLEND_MODES, type BlendMode, type ContourWire, type GlowFields, type GradientStyleName, type Rgb3, type StyleGradient } from '../../../model/types.ts'
import { GradientField, GradientMethod } from '../../widgets/gradientField.tsx'
import { ContourPicker } from '../../widgets/contourPicker.tsx'
import { patternThumb, type Pattern } from '../../../model/patterns.ts'
import { Check, ColorField, Dropdown, Field, ImageCanvas, Slider } from '../../widgets/widgets.tsx'

export function Percent({ label, value, onChange }: { label: string; value: number; onChange: (v: number) => void }) {
  return (
    <Field label={label}>
      <Slider value={Math.round(value * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => onChange(v / 100)} width={200} />
    </Field>
  )
}

export function Pixels({ label, value, min, max, onChange, unit = 'px' }: { label: string; value: number; min: number; max: number; onChange: (v: number) => void; unit?: string }) {
  return (
    <Field label={label}>
      <Slider value={value} min={min} max={max} format={(v) => `${v} ${unit}`} onChange={onChange} width={200} />
    </Field>
  )
}

export function Mode({ value, onChange }: { value: BlendMode; onChange: (m: BlendMode) => void }) {
  return (
    <Field label="Blend Mode:">
      <Dropdown<BlendMode> value={value} options={BLEND_MODES} width={150} onChange={onChange} />
    </Field>
  )
}

export const GRADIENT_STYLE_OPTIONS: ReadonlyArray<{ id: GradientStyleName; label: string }> = [
  { id: 'linear', label: 'Linear' },
  { id: 'radial', label: 'Radial' },
  { id: 'angle', label: 'Angle' },
  { id: 'reflected', label: 'Reflected' },
  { id: 'diamond', label: 'Diamond' },
]

export function PatternPicker({ selected, onPick }: { selected: string | undefined; onPick: (p: Pattern) => void }) {
  const patterns = useApp((s) => s.patterns)
  return (
    <span className="pattern-picker">
      {patterns.map((p) => (
        <span key={p.id} className={p.id === selected ? 'pattern-swatch selected' : 'pattern-swatch'} title={`${p.name} (${p.w} × ${p.h})`} onPointerUp={() => onPick(p)}>
          <ImageCanvas width={32} height={32} data={patternThumb(p, 32)} />
        </span>
      ))}
    </span>
  )
}

export function GradientFields({ value, onChange }: { value: StyleGradient; onChange: (patch: Partial<StyleGradient>) => void }) {
  return (
    <>
      <Field label="Gradient:">
        <GradientField value={value} onChange={(g) => onChange(g)} />
        <Check label="Reverse" checked={value.reverse} onChange={(reverse) => onChange({ reverse })} />
      </Field>
      <Field label="Method:">
        <GradientMethod value={value.interpolation} width={150} onChange={(interpolation) => onChange({ interpolation })} />
      </Field>
      <Field label="Style:">
        <Dropdown<GradientStyleName> value={value.style} options={GRADIENT_STYLE_OPTIONS} width={150} onChange={(style) => onChange({ style })} />
      </Field>
      <Pixels label="Angle:" value={value.angle} min={-180} max={180} unit="°" onChange={(angle) => onChange({ angle })} />
      <Pixels label="Scale:" value={value.scale} min={10} max={150} unit="%" onChange={(scale) => onChange({ scale })} />
    </>
  )
}

type GlowPatch = Partial<GlowFields> & { color?: Rgb3 }

export function GlowFill({ value, onChange }: { value: GlowFields & { readonly color: Rgb3 }; onChange: (patch: GlowPatch) => void }) {
  const gradient = value.gradient ?? { from: value.color, to: value.color, from_opacity: 1, to_opacity: 0 }
  const isGradient = value.fill_type === 'gradient'
  return (
    <Field label="Fill:">
      <span className="glow-fill">
        <span className={isGradient ? 'radio' : 'radio on'} role="radio" aria-checked={!isGradient} aria-label="Solid color" tabIndex={0} onPointerUp={() => onChange({ fill_type: 'color' })}>
          <span className="radio-dot" />
        </span>
        <ColorField value={value.color} onChange={(color) => onChange({ color })} />
        <span className={isGradient ? 'radio on' : 'radio'} role="radio" aria-checked={isGradient} aria-label="Gradient" tabIndex={0} onPointerUp={() => onChange({ fill_type: 'gradient', gradient })}>
          <span className="radio-dot" />
        </span>
        <GradientField value={gradient} width={110} onChange={(g) => onChange({ fill_type: 'gradient', gradient: g })} />
      </span>
    </Field>
  )
}

export function GlowQuality({ value, onChange }: { value: GlowFields; onChange: (patch: GlowPatch) => void }) {
  return (
    <>
      <Quality contour={value.contour} antiAliased={!!value.anti_aliased} onChange={onChange} />
      <Pixels label="Range:" value={value.range ?? 50} min={1} max={100} unit="%" onChange={(range) => onChange({ range })} />
      <Percent label="Jitter:" value={value.jitter ?? 0} onChange={(jitter) => onChange({ jitter })} />
    </>
  )
}

export function Quality({ label = 'Contour:', contour, antiAliased, onChange }: { label?: string; contour: ContourWire | undefined; antiAliased: boolean; onChange: (patch: { contour?: ContourWire; anti_aliased?: boolean }) => void }) {
  return (
    <Field label={label}>
      <ContourPicker value={contour} antiAliased={antiAliased} onChange={(c) => onChange({ contour: c })} onAntiAliased={(on) => onChange({ anti_aliased: on })} />
    </Field>
  )
}

export function EffectCheck({ id, checked, onChange }: { id: EffectKey; checked: boolean; onChange: (id: EffectKey, enabled: boolean) => void }) {
  return (
    <span
      className={checked ? 'check-box on' : 'check-box'}
      role="checkbox"
      aria-checked={checked}
      onPointerDown={(e) => e.stopPropagation()}
      onPointerUp={() => onChange(id, !checked)}
    >
      {checked ? '✓' : ''}
    </span>
  )
}

import { Field, Slider } from './widgets.tsx'

export interface SliderFieldProps {
  readonly label: string
  readonly name?: string | undefined
  readonly value: number
  readonly min: number
  readonly max: number
  readonly step?: number
  readonly unit?: string
  readonly format?: (v: number) => string
  readonly width: number
  readonly onChange: (v: number) => void
}

export function sliderText(unit = ''): (v: number) => string {
  return (v) => `${v}${unit}`
}

export function SliderField({ label, name, value, min, max, step, unit, format, width, onChange }: SliderFieldProps) {
  return (
    <Field label={label} {...(name ? { name } : {})}>
      <Slider
        value={value}
        min={min}
        max={max}
        {...(step !== undefined ? { step } : {})}
        format={format ?? sliderText(unit)}
        onChange={onChange}
        width={width}
      />
    </Field>
  )
}

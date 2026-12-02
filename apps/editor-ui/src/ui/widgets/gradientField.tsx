import { useState } from 'react'
import { GRADIENT_INTERPOLATIONS, gradientSwatch, isSimple, resolveGradient, type GradientDef, type GradientInterpolation } from '../../model/gradient.ts'
import { useApp } from '../../state/store.ts'
import type { GradientStops } from '../../model/types.ts'
import { GradientEditor } from '../dialogs/edit/gradientEditor.tsx'
import { Dropdown, ImageCanvas } from './widgets.tsx'

function defOf(g: GradientStops): GradientDef {
  if (g.stops) {
    return {
      name: 'Custom',
      colors: g.stops,
      opacities: g.opacity_stops ?? [
        { at: 0, mid: 0.5, opacity: 1 },
        { at: 1, mid: 0.5, opacity: 1 },
      ],
    }
  }
  return {
    name: 'Custom',
    colors: [
      { at: 0, mid: 0.5, color: g.from },
      { at: 1, mid: 0.5, color: g.to },
    ],
    opacities: [
      { at: 0, mid: 0.5, opacity: g.from_opacity ?? 1 },
      { at: 1, mid: 0.5, opacity: g.to_opacity ?? 1 },
    ],
  }
}

export function gradientStopsOf(def: GradientDef, fg: GradientStops['from'], bg: GradientStops['from']): GradientStops {
  const g = resolveGradient(def, false, fg, bg)
  const first = g.colors[0]!
  const last = g.colors[g.colors.length - 1]!
  const ends = {
    from: first.color,
    to: last.color,
    from_opacity: g.opacities[0]?.opacity ?? 1,
    to_opacity: g.opacities[g.opacities.length - 1]?.opacity ?? 1,
  }
  if (isSimple(g)) return { ...ends, stops: undefined, opacity_stops: undefined }
  return { ...ends, stops: g.colors, opacity_stops: g.opacities }
}

export function GradientField({ value, onChange, width = 160 }: { value: GradientStops; onChange: (g: GradientStops) => void; width?: number }) {
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const [editing, setEditing] = useState(false)
  const def = defOf(value)
  return (
    <>
      <span className="gradient-field" title="Click to edit the gradient" onPointerUp={() => setEditing(true)}>
        <ImageCanvas width={width} height={18} data={gradientSwatch(width, 18, resolveGradient(def, false, fg, bg), null, value.interpolation ?? 'classic')} />
      </span>
      {editing ? (
        <GradientEditor
          initial={def}
          onCancel={() => setEditing(false)}
          onOk={(next) => {
            setEditing(false)
            onChange(gradientStopsOf(next, fg, bg))
          }}
        />
      ) : null}
    </>
  )
}

export function GradientMethod({ value, onChange, width = 110 }: { value: GradientInterpolation | undefined; onChange: (v: GradientInterpolation) => void; width?: number }) {
  return <Dropdown<GradientInterpolation> value={value ?? 'classic'} options={GRADIENT_INTERPOLATIONS} width={width} onChange={onChange} />
}

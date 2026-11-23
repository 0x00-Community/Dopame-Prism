import { useEffect, useRef, useState } from 'react'
import { GRADIENT_PRESETS, gradientStops, gradientSwatch, type GradientPreset } from '../../core/gradient.ts'
import { useApp } from '../../core/store.ts'
import { Icon, ImageCanvas } from '../widgets.tsx'

// The options bar's gradient picker: the current gradient, opening the Basics
// presets as Photoshop's Gradient picker does.
export function GradientPicker({ preset, reverse, onPick }: { preset: GradientPreset; reverse: boolean; onPick: (p: GradientPreset) => void }) {
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  useEffect(() => {
    if (!open) return
    const close = (e: PointerEvent) => {
      if (ref.current && !ref.current.contains(e.target as Node)) setOpen(false)
    }
    window.addEventListener('pointerdown', close)
    return () => window.removeEventListener('pointerdown', close)
  }, [open])
  const [from, to] = gradientStops(preset, reverse, fg, bg)
  return (
    <span className="gradient-picker" ref={ref}>
      <span className={open ? 'gradient-swatch open' : 'gradient-swatch'} title="Click to open the Gradient picker" onPointerDown={() => setOpen(!open)}>
        <ImageCanvas width={96} height={18} data={gradientSwatch(96, 18, from, to, null)} />
        <Icon name="chevronDown" size={10} />
      </span>
      {open ? (
        <div className="gradient-presets">
          <div className="gradient-presets-title">Basics</div>
          {GRADIENT_PRESETS.map(([id, label]) => {
            const [f, t] = gradientStops(id, false, fg, bg)
            return (
              <div
                key={id}
                className={id === preset ? 'gradient-preset selected' : 'gradient-preset'}
                title={label}
                onPointerUp={() => {
                  setOpen(false)
                  onPick(id)
                }}
              >
                <ImageCanvas width={32} height={32} data={gradientSwatch(32, 32, f, t, null)} />
                <span>{label}</span>
              </div>
            )
          })}
        </div>
      ) : null}
    </span>
  )
}

import { useRef, useState } from 'react'
import { GRADIENT_PRESETS, gradientSwatch, resolveGradient, type GradientDef, type GradientInterpolation } from '../../model/gradient.ts'
import { store, useApp } from '../../state/store.ts'
import { Popover } from '../widgets/popover.tsx'
import { Icon, ImageCanvas } from '../widgets/widgets.tsx'

export function GradientPresetGrid({ current, onPick, onRemove }: { current: GradientDef; onPick: (d: GradientDef) => void; onRemove?: (i: number) => void }) {
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const saved = useApp((s) => s.gradientPresets)
  const tile = (def: GradientDef, key: string, saved: number | null) => (
    <div
      key={key}
      className={def === current ? 'gradient-preset selected' : 'gradient-preset'}
      title={saved !== null && onRemove ? `${def.name} (Alt-click to delete)` : def.name}
      onPointerUp={(e) => {
        if (e.altKey && saved !== null && onRemove) onRemove(saved)
        else onPick(def)
      }}
    >
      <ImageCanvas width={32} height={32} data={gradientSwatch(32, 32, resolveGradient(def, false, fg, bg), null)} />
      <span>{def.name}</span>
    </div>
  )
  return (
    <>
      <div className="gradient-presets-title">Basics</div>
      <div className="gradient-preset-list">{GRADIENT_PRESETS.map((d, i) => tile(d, `b${i}`, null))}</div>
      {saved.length > 0 ? (
        <>
          <div className="gradient-presets-title">Saved</div>
          <div className="gradient-preset-list">{saved.map((d, i) => tile(d, `s${i}`, i))}</div>
        </>
      ) : null}
    </>
  )
}

export function GradientPicker({ def, reverse, method = 'classic', onPick }: { def: GradientDef; reverse: boolean; method?: GradientInterpolation; onPick: (d: GradientDef) => void }) {
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  return (
    <span className="gradient-picker" ref={ref}>
      <span className={open ? 'gradient-swatch open' : 'gradient-swatch'}>
        <span title="Click to edit the gradient" onPointerUp={() => store.set({ dialog: 'gradientEditor' })}>
          <ImageCanvas width={96} height={18} data={gradientSwatch(96, 18, resolveGradient(def, reverse, fg, bg), null, method)} />
        </span>
        <span className="gradient-chevron" title="Click to open the Gradient picker" onPointerDown={() => setOpen(!open)}>
          <Icon name="chevronDown" size={10} />
        </span>
      </span>
      {open ? (
        <Popover anchor={ref} gap={4} onClose={() => setOpen(false)} className="gradient-presets">
          <GradientPresetGrid
            current={def}
            onPick={(d) => {
              setOpen(false)
              onPick(d)
            }}
          />
        </Popover>
      ) : null}
    </span>
  )
}

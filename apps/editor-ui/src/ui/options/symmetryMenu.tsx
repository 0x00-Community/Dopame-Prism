import { useRef, useState } from 'react'
import { store, useApp } from '../../state/store.ts'
import { MAX_SEGMENTS, NO_SYMMETRY, SYMMETRY_MODES, type SymmetryMode, type SymmetrySettings } from '../../paint/symmetry.ts'
import { Popover } from '../widgets/popover.tsx'
import { Field, Icon, NumberField } from '../widgets/widgets.tsx'

function setSymmetry(patch: Partial<SymmetrySettings>): void {
  store.set((s) => ({ symmetry: { ...s.symmetry, ...patch } }))
}

export function SymmetryMenu() {
  const symmetry = useApp((s) => s.symmetry)
  const [open, setOpen] = useState(false)
  const anchor = useRef<HTMLButtonElement>(null)
  const on = symmetry.mode !== 'off'
  const pick = (mode: SymmetryMode) => {
    setSymmetry({ mode })
    setOpen(false)
  }
  const label = on ? `Paint Symmetry: ${SYMMETRY_MODES.find((m) => m.id === symmetry.mode)?.label ?? ''}` : 'Set paint symmetry options'
  return (
    <span className="symmetry-anchor">
      <button
        ref={anchor}
        className={on ? 'icon-button symmetry-button on' : 'icon-button symmetry-button'}
        title={label}
        aria-label={label}
        aria-haspopup="true"
        aria-expanded={open}
        onClick={() => setOpen(!open)}
      >
        <Icon name="symmetry" size={15} />
        <Icon name="chevronDown" size={10} />
      </button>
      {open ? (
        <Popover anchor={anchor} onClose={() => setOpen(false)} className="tool-flyout symmetry-menu">
          <div className="tool-flyout-item" role="menuitemradio" aria-checked={!on} onPointerUp={() => pick('off')}>
            <span className="tool-flyout-mark">{on ? '' : '✓'}</span>
            <span className="tool-flyout-label">Off</span>
          </div>
          <div className="menu-separator" />
          {SYMMETRY_MODES.map((m) => (
            <div key={m.id} className="tool-flyout-item" role="menuitemradio" aria-checked={symmetry.mode === m.id} onPointerUp={() => pick(m.id)}>
              <span className="tool-flyout-mark">{symmetry.mode === m.id ? '✓' : ''}</span>
              <span className="tool-flyout-label">{m.label}</span>
            </div>
          ))}
          <div className="menu-separator" />
          <div className="symmetry-fields">
            <Field label="Segments:">
              <NumberField
                value={symmetry.segments}
                min={2}
                max={MAX_SEGMENTS}
                disabled={symmetry.mode !== 'radial' && symmetry.mode !== 'mandala'}
                onChange={(segments) => setSymmetry({ segments })}
              />
            </Field>
            <Field label="Angle:">
              <NumberField value={symmetry.angle} min={-180} max={180} unit="°" disabled={!on} onChange={(angle) => setSymmetry({ angle })} />
            </Field>
          </div>
          <div className="menu-separator" />
          <div
            className="tool-flyout-item"
            role="menuitem"
            onPointerUp={() => {
              setSymmetry({ cx: NO_SYMMETRY.cx, cy: NO_SYMMETRY.cy, angle: NO_SYMMETRY.angle })
              setOpen(false)
            }}
          >
            <span className="tool-flyout-mark" />
            <span className="tool-flyout-label">Reset to Canvas Center</span>
          </div>
        </Popover>
      ) : null}
    </span>
  )
}

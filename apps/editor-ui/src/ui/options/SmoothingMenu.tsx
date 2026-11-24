import { useRef, useState } from 'react'
import * as actions from '../../core/actions.ts'
import type { BrushSettings } from '../../core/store.ts'
import { Popover } from '../popover.tsx'
import { Check, Icon } from '../widgets.tsx'

const OPTIONS: readonly { key: 'smoothPulled' | 'smoothCatchUp' | 'smoothCatchUpEnd' | 'smoothZoom'; label: string }[] = [
  { key: 'smoothPulled', label: 'Pulled String Mode' },
  { key: 'smoothCatchUp', label: 'Stroke Catch-up' },
  { key: 'smoothCatchUpEnd', label: 'Catch-up on Stroke End' },
  { key: 'smoothZoom', label: 'Adjust for Zoom' },
]

export function SmoothingMenu({ brush }: { brush: BrushSettings }) {
  const [open, setOpen] = useState(false)
  const anchor = useRef<HTMLButtonElement>(null)
  return (
    <span className="smoothing-anchor">
      <button
        ref={anchor}
        className="icon-button"
        title="Set additional smoothing options"
        aria-label="Smoothing options"
        aria-haspopup="true"
        aria-expanded={open}
        onClick={() => setOpen(!open)}
      >
        <Icon name="settings" size={14} />
      </button>
      {open ? (
        <Popover anchor={anchor} onClose={() => setOpen(false)} className="tool-flyout smoothing-menu">
          {OPTIONS.map((o) => (
            <div key={o.key} className="smoothing-option">
              <Check label={o.label} checked={brush[o.key]} onChange={(v) => actions.adjustBrush({ [o.key]: v })} />
            </div>
          ))}
        </Popover>
      ) : null}
    </span>
  )
}

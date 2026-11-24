import { useRef, type ComponentType } from 'react'
import { store, useApp, type AppState } from '../core/store.ts'
import { BrushSettingsPanel } from './BrushSettingsPanel.tsx'
import { HistogramPanel } from './HistogramPanel.tsx'
import { InfoPanel } from './InfoPanel.tsx'
import { LayerCompsPanel } from './LayerCompsPanel.tsx'
import { NavigatorPanel } from './NavigatorPanel.tsx'
import { HistoryPanel } from './panels.tsx'
import { TypePanel } from './TypePanel.tsx'
import { Popover } from './popover.tsx'
import { Icon, type IconName } from './widgets.tsx'

type StripKey = 'history' | 'navigator' | 'info' | 'histogram' | 'brush' | 'type' | 'comps'

export const STRIP: ReadonlyArray<{ key: StripKey; label: string; icon: IconName; panel: ComponentType }> = [
  { key: 'history', label: 'History', icon: 'history', panel: HistoryPanel },
  { key: 'navigator', label: 'Navigator', icon: 'image', panel: NavigatorPanel },
  { key: 'histogram', label: 'Histogram', icon: 'adjust', panel: HistogramPanel },
  { key: 'info', label: 'Info', icon: 'info', panel: InfoPanel },
  { key: 'brush', label: 'Brush Settings', icon: 'brush', panel: BrushSettingsPanel },
  { key: 'type', label: 'Character', icon: 'type', panel: TypePanel },
  { key: 'comps', label: 'Layer Comps', icon: 'copy', panel: LayerCompsPanel },
]

export function stripPanels(s: AppState, key: string, open: boolean): AppState['panels'] {
  const next = { ...s.panels }
  for (const p of STRIP) next[p.key] = false
  next[key as StripKey] = open
  return next
}

export function DockStrip() {
  const panels = useApp((s) => s.panels)
  const open = STRIP.find((p) => panels[p.key])
  const Flyout = open?.panel
  const strip = useRef<HTMLDivElement>(null)
  const icons = useRef<Record<string, HTMLButtonElement | null>>({})
  return (
    <div className="dock-strip-wrap">
      {Flyout ? (
        <Popover
          anchor={() => icons.current[open.key]?.getBoundingClientRect() ?? null}
          side="left"
          owner={strip}
          onClose={() => store.set((s) => ({ panels: stripPanels(s, open.key, false) }))}
          className="dock-flyout"
        >
          <div className="dock-flyout-body" data-flyout={open.key}>
            <Flyout />
          </div>
        </Popover>
      ) : null}
      <div className="dock-strip" ref={strip}>
        {STRIP.map((p) => (
          <button
            key={p.key}
            ref={(el) => {
              icons.current[p.key] = el
            }}
            className={panels[p.key] ? 'dock-icon on' : 'dock-icon'}
            title={p.label}
            aria-label={p.label}
            onClick={() => store.set((s) => ({ panels: stripPanels(s, p.key, !s.panels[p.key]) }))}
          >
            <Icon name={p.icon} size={16} />
          </button>
        ))}
      </div>
    </div>
  )
}

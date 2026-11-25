import { useRef, useState, type ComponentType } from 'react'
import { store, useApp, type AppState } from '../../state/store.ts'
import { dragSession } from '../widgets/drag.ts'
import { BrushSettingsPanel } from '../panels/brushSettings.tsx'
import { HistogramPanel } from '../panels/histogram.tsx'
import { InfoPanel } from '../panels/info.tsx'
import { LayerCompsPanel } from '../panels/layerComps.tsx'
import { NavigatorPanel } from '../panels/navigator.tsx'
import { HistoryPanel } from '../panels/index.tsx'
import { TypePanel } from '../panels/type.tsx'
import { NotesPanel } from '../panels/notes.tsx'
import { MeasurementPanel } from '../panels/measurement.tsx'
import { ToolPresetsPanel } from '../panels/toolPresets.tsx'
import { CloneSourcePanel } from '../panels/cloneSource.tsx'
import { GradientsPanel, PatternsPanel, ShapesPanel } from '../panels/presets.tsx'
import { GlyphsPanel } from '../panels/glyphs.tsx'
import { TextStylesPanel } from '../panels/textStyles.tsx'
import { Icon } from '../widgets/widgets.tsx'

type FloatingKey = 'history' | 'navigator' | 'info' | 'histogram' | 'brush' | 'type' | 'comps' | 'notes' | 'measure' | 'toolPresets' | 'cloneSource' | 'gradients' | 'patterns' | 'shapes' | 'glyphs' | 'textStyles'

const FLOATING: ReadonlyArray<{ key: FloatingKey; panel: ComponentType; wide?: boolean }> = [
  { key: 'history', panel: HistoryPanel },
  { key: 'navigator', panel: NavigatorPanel },
  { key: 'histogram', panel: HistogramPanel },
  { key: 'info', panel: InfoPanel },
  { key: 'brush', panel: BrushSettingsPanel },
  { key: 'type', panel: TypePanel },
  { key: 'comps', panel: LayerCompsPanel },
  { key: 'notes', panel: NotesPanel },
  { key: 'measure', panel: MeasurementPanel, wide: true },
  { key: 'toolPresets', panel: ToolPresetsPanel },
  { key: 'cloneSource', panel: CloneSourcePanel },
  { key: 'gradients', panel: GradientsPanel },
  { key: 'patterns', panel: PatternsPanel },
  { key: 'shapes', panel: ShapesPanel },
  { key: 'glyphs', panel: GlyphsPanel, wide: true },
  { key: 'textStyles', panel: TextStylesPanel },
]

export function floatingPanels(s: AppState, key: string, open: boolean): AppState['panels'] {
  const next = { ...s.panels }
  for (const p of FLOATING) next[p.key] = false
  next[key as FloatingKey] = open
  return next
}

export function FloatingPanel() {
  const panels = useApp((s) => s.panels)
  const open = FLOATING.find((p) => panels[p.key])
  const [at, setAt] = useState<{ x: number; y: number } | null>(null)
  const box = useRef<HTMLDivElement>(null)
  if (!open) return null
  const Body = open.panel
  const close = () => store.set((s) => ({ panels: floatingPanels(s, open.key, false) }))
  const drag = (e: React.PointerEvent) => {
    const el = box.current
    const parent = el?.offsetParent?.getBoundingClientRect()
    if (!el || !parent || (e.target as HTMLElement).closest('button')) return
    const r = el.getBoundingClientRect()
    const dx = e.clientX - r.left
    const dy = e.clientY - r.top
    dragSession(
      (ev) => setAt({ x: Math.max(0, ev.clientX - parent.left - dx), y: Math.max(0, ev.clientY - parent.top - dy) }),
      () => undefined,
    )
  }
  return (
    <div ref={box} className={open.wide ? 'floating-panel wide' : 'floating-panel'} style={at ? { left: at.x, top: at.y } : undefined}>
      <div className="floating-panel-grip" onPointerDown={drag}>
        <button className="floating-panel-close" title="Close" aria-label="Close" onClick={close}>
          <Icon name="x" size={10} />
        </button>
      </div>
      <div className="dock-flyout-body" data-flyout={open.key}>
        <Body />
      </div>
    </div>
  )
}

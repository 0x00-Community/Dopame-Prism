import type { AppState } from '../../state/store.ts'
import { floatingPanels } from './floatingPanel.tsx'

type PanelKey = keyof AppState['panels']

export interface PanelItem {
  readonly label: string
  readonly panel: PanelKey
  readonly tab: string
  readonly index: number
  readonly keys?: string
}

const DOCKED: ReadonlySet<PanelKey> = new Set(['color', 'properties', 'layers'])

export const PANEL_ITEMS: readonly PanelItem[] = [
  { label: 'Actions', panel: 'history', tab: 'history', index: 1, keys: '⌥F9' },
  { label: 'Adjustments', panel: 'properties', tab: 'properties', index: 1 },
  { label: 'Brush Settings', panel: 'brush', tab: 'brushSettings', index: 0, keys: 'F5' },
  { label: 'Brushes', panel: 'brush', tab: 'brushSettings', index: 1 },
  { label: 'Channels', panel: 'layers', tab: 'layers', index: 1 },
  { label: 'Character', panel: 'type', tab: 'type', index: 0 },
  { label: 'Character Styles', panel: 'textStyles', tab: 'textStyles', index: 0 },
  { label: 'Clone Source', panel: 'cloneSource', tab: 'cloneSource', index: 0 },
  { label: 'Color', panel: 'color', tab: 'color', index: 0, keys: 'F6' },
  { label: 'Glyphs', panel: 'glyphs', tab: 'glyphs', index: 0 },
  { label: 'Gradients', panel: 'gradients', tab: 'gradients', index: 0 },
  { label: 'Histogram', panel: 'histogram', tab: 'histogram', index: 0 },
  { label: 'History', panel: 'history', tab: 'history', index: 0 },
  { label: 'Info', panel: 'info', tab: 'info', index: 0, keys: 'F8' },
  { label: 'Layer Comps', panel: 'comps', tab: 'comps', index: 0 },
  { label: 'Layers', panel: 'layers', tab: 'layers', index: 0, keys: 'F7' },
  { label: 'Measurement Log', panel: 'measure', tab: 'measure', index: 0 },
  { label: 'Navigator', panel: 'navigator', tab: 'navigator', index: 0 },
  { label: 'Notes', panel: 'notes', tab: 'notes', index: 0 },
  { label: 'Paragraph', panel: 'type', tab: 'type', index: 1 },
  { label: 'Paragraph Styles', panel: 'textStyles', tab: 'textStyles', index: 1 },
  { label: 'Paths', panel: 'layers', tab: 'layers', index: 2 },
  { label: 'Patterns', panel: 'patterns', tab: 'patterns', index: 0 },
  { label: 'Properties', panel: 'properties', tab: 'properties', index: 0 },
  { label: 'Shapes', panel: 'shapes', tab: 'shapes', index: 0 },
  { label: 'Swatches', panel: 'color', tab: 'color', index: 1 },
  { label: 'Tool Presets', panel: 'toolPresets', tab: 'toolPresets', index: 0 },
]

export function panelItem(label: string): PanelItem {
  return PANEL_ITEMS.find((p) => p.label === label)!
}

export function panelShown(s: AppState, p: PanelItem): boolean {
  return s.panels[p.panel] && (s.tabs[p.tab] ?? 0) === p.index
}

export function togglePanel(s: AppState, p: PanelItem): Partial<AppState> {
  if (panelShown(s, p)) return { panels: DOCKED.has(p.panel) ? { ...s.panels, [p.panel]: false } : floatingPanels(s, p.panel, false) }
  return {
    panels: DOCKED.has(p.panel) ? { ...s.panels, [p.panel]: true } : floatingPanels(s, p.panel, true),
    tabs: { ...s.tabs, [p.tab]: p.index },
  }
}

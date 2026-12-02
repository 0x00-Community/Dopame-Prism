import type { AppState } from '../../state/store.ts'
import { floatingPanels, isFloating } from '../../state/panels.ts'

type PanelKey = keyof AppState['panels']

export interface PanelItem {
  readonly id: string
  readonly label: string
  readonly panel: PanelKey
  readonly tab: string
  readonly index: number
  readonly keys?: string
}


export const PANEL_ITEMS: readonly PanelItem[] = [
  { id: 'actions', label: 'Actions', panel: 'history', tab: 'history', index: 1, keys: '⌥F9' },
  { id: 'adjustments', label: 'Adjustments', panel: 'properties', tab: 'properties', index: 1 },
  { id: 'brushSettings', label: 'Brush Settings', panel: 'brush', tab: 'brushSettings', index: 0, keys: 'F5' },
  { id: 'brushes', label: 'Brushes', panel: 'brush', tab: 'brushSettings', index: 1 },
  { id: 'channels', label: 'Channels', panel: 'layers', tab: 'layers', index: 1 },
  { id: 'character', label: 'Character', panel: 'type', tab: 'type', index: 0 },
  { id: 'characterStyles', label: 'Character Styles', panel: 'textStyles', tab: 'textStyles', index: 0 },
  { id: 'cloneSource', label: 'Clone Source', panel: 'cloneSource', tab: 'cloneSource', index: 0 },
  { id: 'color', label: 'Color', panel: 'color', tab: 'color', index: 0, keys: 'F6' },
  { id: 'glyphs', label: 'Glyphs', panel: 'glyphs', tab: 'glyphs', index: 0 },
  { id: 'gradients', label: 'Gradients', panel: 'gradients', tab: 'gradients', index: 0 },
  { id: 'histogram', label: 'Histogram', panel: 'histogram', tab: 'histogram', index: 0 },
  { id: 'history', label: 'History', panel: 'history', tab: 'history', index: 0 },
  { id: 'info', label: 'Info', panel: 'info', tab: 'info', index: 0, keys: 'F8' },
  { id: 'layerComps', label: 'Layer Comps', panel: 'comps', tab: 'comps', index: 0 },
  { id: 'layers', label: 'Layers', panel: 'layers', tab: 'layers', index: 0, keys: 'F7' },
  { id: 'measurementLog', label: 'Measurement Log', panel: 'measure', tab: 'measure', index: 0 },
  { id: 'navigator', label: 'Navigator', panel: 'navigator', tab: 'navigator', index: 0 },
  { id: 'notes', label: 'Notes', panel: 'notes', tab: 'notes', index: 0 },
  { id: 'paragraph', label: 'Paragraph', panel: 'type', tab: 'type', index: 1 },
  { id: 'paragraphStyles', label: 'Paragraph Styles', panel: 'textStyles', tab: 'textStyles', index: 1 },
  { id: 'paths', label: 'Paths', panel: 'layers', tab: 'layers', index: 2 },
  { id: 'patterns', label: 'Patterns', panel: 'patterns', tab: 'patterns', index: 0 },
  { id: 'properties', label: 'Properties', panel: 'properties', tab: 'properties', index: 0 },
  { id: 'shapes', label: 'Shapes', panel: 'shapes', tab: 'shapes', index: 0 },
  { id: 'swatches', label: 'Swatches', panel: 'color', tab: 'color', index: 1 },
  { id: 'toolPresets', label: 'Tool Presets', panel: 'toolPresets', tab: 'toolPresets', index: 0 },
]

export function panelItem(label: string): PanelItem {
  return PANEL_ITEMS.find((p) => p.label === label)!
}

export function panelShown(s: AppState, p: PanelItem): boolean {
  return s.panels[p.panel] && (s.tabs[p.tab] ?? 0) === p.index
}

function showPanel(s: AppState, panel: PanelKey, open: boolean): AppState['panels'] {
  return isFloating(panel) ? floatingPanels(s, panel, open) : { ...s.panels, [panel]: open }
}

export function togglePanel(s: AppState, p: PanelItem): Partial<AppState> {
  if (panelShown(s, p)) return { panels: showPanel(s, p.panel, false) }
  return { panels: showPanel(s, p.panel, true), tabs: { ...s.tabs, [p.tab]: p.index } }
}

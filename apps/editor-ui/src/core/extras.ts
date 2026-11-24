import type { AppState } from './store.ts'

export type ExtraKey = 'layerEdges' | 'selectionEdges' | 'targetPath' | 'grid' | 'guides' | 'pixelGrid' | 'notes' | 'count'

const FIELD = {
  layerEdges: 'showLayerEdges',
  selectionEdges: 'showSelectionEdges',
  targetPath: 'showTargetPath',
  grid: 'showGrid',
  guides: 'showGuides',
  pixelGrid: 'pixelGrid',
  notes: 'showNotes',
  count: 'showCount',
} as const satisfies Record<ExtraKey, keyof AppState>

export const EXTRA_ITEMS: readonly { readonly key: ExtraKey; readonly label: string; readonly keys?: string }[] = [
  { key: 'layerEdges', label: 'Layer Edges' },
  { key: 'selectionEdges', label: 'Selection Edges' },
  { key: 'targetPath', label: 'Target Path', keys: '⇧⌘H' },
  { key: 'grid', label: 'Grid', keys: "⌘'" },
  { key: 'guides', label: 'Guides', keys: '⌘;' },
  { key: 'pixelGrid', label: 'Pixel Grid' },
  { key: 'notes', label: 'Notes' },
  { key: 'count', label: 'Count' },
]

export function extraChecked(s: AppState, key: ExtraKey): boolean {
  return s[FIELD[key]]
}

export function extraShown(s: AppState, key: ExtraKey): boolean {
  return s.extras && s[FIELD[key]]
}

export function toggleExtra(s: AppState, key: ExtraKey): Partial<AppState> {
  const on = !extraShown(s, key)
  return { [FIELD[key]]: on, ...(on ? { extras: true } : {}) }
}

export function setAllExtras(on: boolean): Partial<AppState> {
  const out: Partial<Record<(typeof FIELD)[ExtraKey], boolean>> = {}
  for (const k of Object.keys(FIELD) as ExtraKey[]) out[FIELD[k]] = on
  return { ...out, extras: true }
}

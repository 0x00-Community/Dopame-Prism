import { useSyncExternalStore } from 'react'
import type { DocumentSession } from '../session/session.ts'
import { DIALOGS_DEFAULTS, type DialogsState } from './slices/dialogs.ts'
import { DOCS_DEFAULTS, type DocsState } from './slices/docs.ts'
import { MODAL_DEFAULTS, type ModalState } from './slices/modal.ts'
import { PAINT_DEFAULTS, type PaintState } from './slices/paint.ts'
import { PRESETS_DEFAULTS, type PresetsState } from './slices/presets.ts'
import { TOOLS_DEFAULTS, type ToolsState } from './slices/tools.ts'
import { UI_DEFAULTS, type UiState } from './slices/ui.ts'
import { VIEW_DEFAULTS, type ViewState } from './slices/view.ts'

export { SCREEN_MODES, type CanvasMenuTarget, type LayerFilter, type LayerFilterKind } from './slices/ui.ts'
export { IDENTITY_CLONE_XF, NO_SCATTER, type BrushSettings, type CloneOverlay, type CloneSlotState, type CloneXf } from './slices/paint.ts'
export type { ColorReplaceSettings, MixerSettings, PaintMode } from './slices/paint.ts'
export { isTypeMaskTool, isTypeTool, isVerticalTypeTool, type SelectionMode, type ToolId } from './slices/tools.ts'
export type { SnapTargets } from './slices/view.ts'
export type { DialogId } from './slices/dialogs.ts'

export interface AppState extends DocsState, UiState, DialogsState, ToolsState, PaintState, ModalState, ViewState, PresetsState {}

type Listener = () => void

class Store {
  #state: AppState = {
    ...DOCS_DEFAULTS,
    ...UI_DEFAULTS,
    ...DIALOGS_DEFAULTS,
    ...TOOLS_DEFAULTS,
    ...PAINT_DEFAULTS,
    ...MODAL_DEFAULTS,
    ...VIEW_DEFAULTS,
    ...PRESETS_DEFAULTS,
  }
  readonly #listeners = new Set<Listener>()

  get state(): AppState {
    return this.#state
  }

  set(patch: Partial<AppState> | ((state: AppState) => Partial<AppState>)): void {
    const next = typeof patch === 'function' ? patch(this.#state) : patch
    this.#state = { ...this.#state, ...next }
    for (const listener of this.#listeners) listener()
  }

  subscribe = (listener: Listener): (() => void) => {
    this.#listeners.add(listener)
    return () => this.#listeners.delete(listener)
  }

  get doc(): DocumentSession | null {
    const id = this.#state.activeDoc
    return this.#state.docs.find((d) => d.id === id) ?? null
  }
}

export const store = new Store()

const TOOL_KEYS = [
  'brush',
  'eraser',
  'tone',
  'focus',
  'bucket',
  'gradient',
  'select',
  'wand',
  'objectSel',
  'eyedropper',
  'moveOptions',
  'zoomOut',
  'eraserMode',
  'cropRatio',
  'cropDelete',
  'pencilAutoErase',
  'mixer',
  'eraseToHistory',
  'spot',
  'remove',
] as const

export type ToolKey = (typeof TOOL_KEYS)[number]

export const TOOL_DEFAULTS: Readonly<Pick<AppState, ToolKey>> = Object.fromEntries(TOOL_KEYS.map((k) => [k, store.state[k]])) as Pick<AppState, ToolKey>

const TOOL_GROUPS: Readonly<Record<string, readonly ToolKey[]>> = {
  eraser: ['eraser', 'eraserMode', 'eraseToHistory'],
  pencil: ['brush', 'pencilAutoErase'],
  mixer: ['brush', 'mixer'],
  backgroundEraser: ['eraser'],
  dodge: ['tone'],
  burn: ['tone'],
  sponge: ['tone'],
  blur: ['focus'],
  sharpen: ['focus'],
  smudge: ['focus'],
  bucket: ['bucket'],
  gradient: ['gradient'],
  wand: ['wand', 'select'],
  quickSelection: ['wand', 'select'],
  objectSelection: ['wand', 'select', 'objectSel'],
  eyedropper: ['eyedropper'],
  colorSampler: ['eyedropper'],
  move: ['moveOptions'],
  zoom: ['zoomOut'],
  crop: ['cropRatio', 'cropDelete'],
  spotHealing: ['brush', 'spot'],
  remove: ['brush', 'remove'],
}

export function toolSettingKeys(tool: string): readonly ToolKey[] {
  return TOOL_GROUPS[tool] ?? (/marquee|lasso|polygon|ellipse/i.test(tool) ? ['select'] : ['brush'])
}

export function resetToolSettings(tool: string | null): void {
  const keys = tool === null ? TOOL_KEYS : toolSettingKeys(tool)
  store.set(Object.fromEntries(keys.map((k) => [k, TOOL_DEFAULTS[k]])) as Partial<AppState>)
}

export function useApp<T>(select: (state: AppState) => T): T {
  return useSyncExternalStore(store.subscribe, () => select(store.state))
}

export function useDoc(): DocumentSession | null {
  const docs = useApp((s) => s.docs)
  const active = useApp((s) => s.activeDoc)
  const doc = docs.find((d) => d.id === active) ?? null
  useSyncExternalStore(
    (listener) => (doc ? doc.subscribe(listener) : () => undefined),
    () => doc?.version ?? -1,
  )
  return doc
}

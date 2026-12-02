import { DEFAULT_PREFS, type Preferences } from '../../platform/prefs.ts'
import type { ToolId } from './tools.ts'
import { loadExtras } from '../../platform/toolbarPrefs.ts'

export type ScreenMode = 'standard' | 'menuBar' | 'full'

export const SCREEN_MODES: readonly ScreenMode[] = ['standard', 'menuBar', 'full']

export type LayerFilterKind = 'pixel' | 'adjustment' | 'type' | 'shape' | 'smart'

export interface LayerFilter {
  readonly mode: 'kind' | 'name' | 'selected' | 'color'
  readonly kinds: readonly LayerFilterKind[]
  readonly name: string
  readonly color?: string
  readonly on: boolean
}

export interface CanvasMenuTarget {
  readonly x: number
  readonly y: number
  readonly cssX: number
  readonly cssY: number
  readonly inside: boolean
  readonly guide: { readonly axis: 'h' | 'v'; readonly index: number } | null
  readonly layers: readonly string[] | null
}

export interface UiState {
  readonly menu: string | null
  readonly status: string
  readonly notice: { readonly kind: 'refusal' | 'info'; readonly text: string; readonly id: number } | null
  readonly flyout: string | null
  readonly canvasMenu: { readonly x: number; readonly y: number; readonly target: CanvasMenuTarget } | null
  readonly panels: {
    readonly color: boolean
    readonly properties: boolean
    readonly layers: boolean
    readonly history: boolean
    readonly navigator: boolean
    readonly info: boolean
    readonly histogram: boolean
    readonly type: boolean
    readonly brush: boolean
    readonly comps: boolean
    readonly notes: boolean
    readonly toolPresets: boolean
    readonly cloneSource: boolean
    readonly gradients: boolean
    readonly patterns: boolean
    readonly shapes: boolean
    readonly glyphs: boolean
    readonly textStyles: boolean
    readonly measure: boolean
  }
  readonly tabs: Readonly<Record<string, number>>
  readonly screenMode: ScreenMode
  readonly panelsHidden: boolean
  readonly workspace: string
  readonly toolbarExtras: readonly string[]
  readonly pointerHud: { readonly lines: readonly string[]; readonly x: number; readonly y: number } | null
  readonly layerFilter: LayerFilter
  readonly layerFilterFocus: boolean
  readonly groupTool: Readonly<Record<string, ToolId>>
  readonly penSeen: boolean
  readonly shortcuts: Readonly<Record<string, string>>
  readonly prefs: Preferences
}

export const UI_DEFAULTS: UiState = {
  menu: null,
  status: 'Starting…',
  notice: null,
  flyout: null,
  canvasMenu: null,
  panels: { color: true, properties: true, layers: true, history: false, navigator: false, info: false, histogram: false, type: false, brush: false, comps: false, notes: false, measure: false, toolPresets: false, cloneSource: false, gradients: false, patterns: false, shapes: false, glyphs: false, textStyles: false },
  tabs: {},
  screenMode: 'standard',
  panelsHidden: false,
  workspace: 'Essentials',
  toolbarExtras: loadExtras(),
  pointerHud: null,
  layerFilter: { mode: 'kind', kinds: [], name: '', on: true },
  layerFilterFocus: false,
  groupTool: {},
  penSeen: false,
  shortcuts: {},
  prefs: DEFAULT_PREFS,
}

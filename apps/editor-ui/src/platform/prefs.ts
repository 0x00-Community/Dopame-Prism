import type { Checker } from '../model/display.ts'
export type PaintingCursor = 'standard' | 'precise' | 'normal' | 'full'
export type OtherCursor = 'standard' | 'precise'
export type GridSize = 'none' | 'small' | 'medium' | 'large'
export type GridColors = 'light' | 'medium' | 'dark'
export type Pasteboard = 'default' | 'black' | 'darkGray' | 'mediumGray' | 'lightGray' | 'custom'
export type Theme = 'proDark' | 'medium' | 'lightGray' | 'light'
export type UiFont = 'small' | 'medium' | 'large'

export interface Preferences {
  readonly paintingCursor: PaintingCursor
  readonly crosshairInTip: boolean
  readonly otherCursor: OtherCursor
  readonly gridSize: GridSize
  readonly gridColors: GridColors
  readonly wheelZoom: boolean
  readonly historyStates: number
  readonly historyMemoryMiB: number
  readonly gpuMemory: number
  readonly rgbPolicy: 'off' | 'preserve' | 'convert'
  readonly askMismatch: boolean
  readonly pasteboard: Pasteboard
  readonly pasteboardCustom: readonly [number, number, number]
  readonly theme: Theme
  readonly uiFont: UiFont
}

export const DEFAULT_PREFS: Preferences = {
  paintingCursor: 'normal',
  crosshairInTip: false,
  otherCursor: 'standard',
  gridSize: 'medium',
  gridColors: 'light',
  wheelZoom: false,
  historyStates: 50,
  historyMemoryMiB: 0,
  gpuMemory: 25,
  rgbPolicy: 'preserve',
  askMismatch: true,
  pasteboard: 'default',
  pasteboardCustom: [40, 40, 40],
  theme: 'proDark',
  uiFont: 'small',
}

const KEY = 'dopame.prefs'

export const MAX_HISTORY_MIB = 65536

export const PASTEBOARDS: ReadonlyArray<readonly [Exclude<Pasteboard, 'custom'>, string, readonly [number, number, number]]> = [
  ['default', 'Default', [40, 40, 40]],
  ['black', 'Black', [0, 0, 0]],
  ['darkGray', 'Dark Gray', [64, 64, 64]],
  ['mediumGray', 'Medium Gray', [128, 128, 128]],
  ['lightGray', 'Light Gray', [192, 192, 192]],
]

export interface RulerColors {
  readonly ground: string
  readonly label: string
  readonly tick: string
  readonly edge: string
}

export interface ThemeDef {
  readonly id: Theme
  readonly label: string
  readonly panel: string
  readonly pasteboard: readonly [number, number, number]
  readonly ruler: RulerColors
}

export const THEMES: readonly ThemeDef[] = [
  {
    id: 'proDark',
    label: 'Pro Dark',
    panel: '#323232',
    pasteboard: [40, 40, 40],
    ruler: { ground: '#323232', label: '#9b9b9b', tick: '#7a7a7a', edge: '#1d1d1d' },
  },
  {
    id: 'medium',
    label: 'Medium Gray',
    panel: '#535353',
    pasteboard: [40, 40, 40],
    ruler: { ground: '#535353', label: '#c0c0c0', tick: '#8c8c8c', edge: '#383838' },
  },
  {
    id: 'lightGray',
    label: 'Light Gray',
    panel: '#b8b8b8',
    pasteboard: [154, 154, 154],
    ruler: { ground: '#b8b8b8', label: '#3e3e3e', tick: '#6e6e6e', edge: '#8a8a8a' },
  },
  {
    id: 'light',
    label: 'Light',
    panel: '#f0f0f0',
    pasteboard: [214, 214, 214],
    ruler: { ground: '#f0f0f0', label: '#555555', tick: '#8a8a8a', edge: '#bdbdbd' },
  },
]

export function rulerColors(theme: Theme): RulerColors {
  return (THEMES.find((t) => t.id === theme) ?? THEMES[0]!).ruler
}

export const UI_FONTS: ReadonlyArray<readonly [UiFont, string]> = [
  ['small', 'Small'],
  ['medium', 'Medium'],
  ['large', 'Large'],
]

export function stepTheme(theme: Theme, step: -1 | 1): Theme {
  const i = THEMES.findIndex((t) => t.id === theme)
  return THEMES[Math.min(THEMES.length - 1, Math.max(0, i + step))]!.id
}

export function pasteboardOf(p: Preferences): readonly [number, number, number] {
  if (p.pasteboard === 'custom') return p.pasteboardCustom
  if (p.pasteboard === 'default') return THEMES.find((t) => t.id === p.theme)?.pasteboard ?? PASTEBOARDS[0]![2]
  return PASTEBOARDS.find(([id]) => id === p.pasteboard)?.[2] ?? PASTEBOARDS[0]![2]
}

const isRgb = (v: unknown): v is [number, number, number] => Array.isArray(v) && v.length === 3 && v.every((c) => typeof c === 'number' && c >= 0 && c <= 255)

const CELLS: Record<GridSize, number> = { none: 0, small: 4, medium: 8, large: 16 }
const COLORS: Record<GridColors, readonly [number, number]> = { light: [1, 0.8], medium: [0.8, 0.6], dark: [0.6, 0.4] }

export function checkerOf(p: Preferences): Checker {
  const [light, dark] = COLORS[p.gridColors]
  return { cell: CELLS[p.gridSize], light, dark }
}

export function loadPrefs(): Preferences {
  try {
    const v: unknown = JSON.parse(globalThis.localStorage?.getItem(KEY) ?? '{}')
    if (!v || typeof v !== 'object' || Array.isArray(v)) return DEFAULT_PREFS
    const o = v as Partial<Record<keyof Preferences, unknown>>
    const pick = <T extends string>(value: unknown, allowed: readonly T[], fallback: T): T => (allowed.includes(value as T) ? (value as T) : fallback)
    return {
      paintingCursor: pick(o.paintingCursor, ['standard', 'precise', 'normal', 'full'], DEFAULT_PREFS.paintingCursor),
      crosshairInTip: typeof o.crosshairInTip === 'boolean' ? o.crosshairInTip : DEFAULT_PREFS.crosshairInTip,
      otherCursor: pick(o.otherCursor, ['standard', 'precise'], DEFAULT_PREFS.otherCursor),
      gridSize: pick(o.gridSize, ['none', 'small', 'medium', 'large'], DEFAULT_PREFS.gridSize),
      gridColors: pick(o.gridColors, ['light', 'medium', 'dark'], DEFAULT_PREFS.gridColors),
      wheelZoom: typeof o.wheelZoom === 'boolean' ? o.wheelZoom : DEFAULT_PREFS.wheelZoom,
      historyStates: typeof o.historyStates === 'number' && o.historyStates >= 1 && o.historyStates <= 1000 ? Math.round(o.historyStates) : DEFAULT_PREFS.historyStates,
      historyMemoryMiB:
        typeof o.historyMemoryMiB === 'number' && o.historyMemoryMiB >= 0 && o.historyMemoryMiB <= MAX_HISTORY_MIB ? Math.round(o.historyMemoryMiB) : DEFAULT_PREFS.historyMemoryMiB,
      gpuMemory: typeof o.gpuMemory === 'number' && o.gpuMemory >= 5 && o.gpuMemory <= 75 ? Math.round(o.gpuMemory) : DEFAULT_PREFS.gpuMemory,
      rgbPolicy: pick(o.rgbPolicy, ['off', 'preserve', 'convert'], DEFAULT_PREFS.rgbPolicy),
      askMismatch: typeof o.askMismatch === 'boolean' ? o.askMismatch : DEFAULT_PREFS.askMismatch,
      pasteboard: pick(o.pasteboard, ['default', 'black', 'darkGray', 'mediumGray', 'lightGray', 'custom'], DEFAULT_PREFS.pasteboard),
      pasteboardCustom: isRgb(o.pasteboardCustom) ? o.pasteboardCustom : DEFAULT_PREFS.pasteboardCustom,
      theme: pick(o.theme, ['proDark', 'medium', 'lightGray', 'light'], DEFAULT_PREFS.theme),
      uiFont: pick(o.uiFont, ['small', 'medium', 'large'], DEFAULT_PREFS.uiFont),
    }
  } catch {
    return DEFAULT_PREFS
  }
}

export function savePrefs(p: Preferences): void {
  try {
    globalThis.localStorage?.setItem(KEY, JSON.stringify(p))
  } catch {
    return
  }
}

export interface AppearanceAttributes {
  readonly 'data-theme': string | null
  readonly 'data-ui-font': string | null
}

export function appearanceAttributes(p: Pick<Preferences, 'theme' | 'uiFont'>): AppearanceAttributes {
  return { 'data-theme': p.theme === 'proDark' ? null : p.theme, 'data-ui-font': p.uiFont === 'small' ? null : p.uiFont }
}

export function applyAppearance(p: Pick<Preferences, 'theme' | 'uiFont'>): void {
  const root = globalThis.document?.documentElement
  if (!root) return
  for (const [name, value] of Object.entries(appearanceAttributes(p))) {
    if (root.getAttribute(name) === value) continue
    if (value === null) root.removeAttribute(name)
    else root.setAttribute(name, value)
  }
}

export function canvasCursor(base: string, painting: boolean, p: Preferences): string {
  if (painting) {
    if (p.paintingCursor === 'precise') return 'crosshair'
    if (p.paintingCursor === 'standard') return 'default'
    return p.crosshairInTip ? 'crosshair' : 'none'
  }
  if (p.otherCursor === 'precise' && base === 'default') return 'crosshair'
  return base
}

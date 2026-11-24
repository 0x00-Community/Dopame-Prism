export type PaintingCursor = 'standard' | 'precise' | 'normal' | 'full'
export type OtherCursor = 'standard' | 'precise'
export type GridSize = 'none' | 'small' | 'medium' | 'large'
export type GridColors = 'light' | 'medium' | 'dark'

export interface Preferences {
  readonly paintingCursor: PaintingCursor
  readonly crosshairInTip: boolean
  readonly otherCursor: OtherCursor
  readonly gridSize: GridSize
  readonly gridColors: GridColors
  readonly wheelZoom: boolean
  readonly historyStates: number
  readonly rgbPolicy: 'off' | 'preserve' | 'convert'
  readonly askMismatch: boolean
}

export const DEFAULT_PREFS: Preferences = {
  paintingCursor: 'normal',
  crosshairInTip: false,
  otherCursor: 'standard',
  gridSize: 'medium',
  gridColors: 'light',
  wheelZoom: false,
  historyStates: 50,
  rgbPolicy: 'preserve',
  askMismatch: true,
}

const KEY = 'dopame.prefs'

const CELLS: Record<GridSize, number> = { none: 0, small: 4, medium: 8, large: 16 }
const COLORS: Record<GridColors, readonly [number, number]> = { light: [1, 0.8], medium: [0.8, 0.6], dark: [0.6, 0.4] }

export interface Checker {
  readonly cell: number
  readonly light: number
  readonly dark: number
}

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
      rgbPolicy: pick(o.rgbPolicy, ['off', 'preserve', 'convert'], DEFAULT_PREFS.rgbPolicy),
      askMismatch: typeof o.askMismatch === 'boolean' ? o.askMismatch : DEFAULT_PREFS.askMismatch,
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

export function canvasCursor(base: string, painting: boolean, p: Preferences): string {
  if (painting) {
    if (p.paintingCursor === 'precise') return 'crosshair'
    if (p.paintingCursor === 'standard') return 'default'
    return p.crosshairInTip ? 'crosshair' : 'none'
  }
  if (p.otherCursor === 'precise' && base === 'default') return 'crosshair'
  return base
}

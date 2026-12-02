import { NO_SCATTER, store, type BrushSettings } from '../store.ts'
import { persisted } from '../../platform/storage.ts'

export interface BrushPreset {
  readonly id: string
  readonly name: string
  readonly group: string
  readonly settings: BrushSettings
  readonly user: boolean
  readonly keepsSize: boolean
}

const BASE: BrushSettings = { size: 30, hardness: 0.8, opacity: 1, flow: 1, angle: 0, roundness: 1, spacing: 0.25, ...NO_SCATTER }

const fade = (n: number) => ({ size: n, angle: n, roundness: n, opacity: n, flow: n })

function preset(group: string, name: string, over: Partial<BrushSettings>): BrushPreset {
  return { id: `${group}/${name}`, name, group, settings: { ...BASE, ...over }, user: false, keepsSize: true }
}

export const BUILT_IN_PRESETS: readonly BrushPreset[] = [
  preset('General Brushes', 'Soft Round', { hardness: 0 }),
  preset('General Brushes', 'Hard Round', { hardness: 1 }),
  preset('General Brushes', 'Soft Round Pressure Opacity', { hardness: 0, transfer: true, opacityControl: 'pressure' }),
  preset('General Brushes', 'Hard Round Pressure Size', { hardness: 1, dynamics: true, sizeControl: 'pressure' }),
  preset('General Brushes', 'Soft Round Pressure Size and Opacity', {
    hardness: 0,
    dynamics: true,
    sizeControl: 'pressure',
    transfer: true,
    opacityControl: 'pressure',
  }),
  preset('Dynamics', 'Ink Pen', { size: 12, hardness: 0.95, spacing: 0.05, dynamics: true, sizeControl: 'pressure', minDiameter: 0.1 }),
  preset('Dynamics', 'Flat Calligraphy', { size: 28, hardness: 1, roundness: 0.18, angle: 45, spacing: 0.04 }),
  preset('Dynamics', 'Tapered Stroke', {
    size: 24,
    hardness: 0.9,
    spacing: 0.05,
    dynamics: true,
    sizeControl: 'fade',
    fadeSteps: fade(120),
    transfer: true,
    opacityControl: 'fade',
  }),
  preset('Dynamics', 'Airbrush Soft Low Flow', { size: 80, hardness: 0, flow: 0.12, spacing: 0.1, airbrush: true }),
  preset('Special Effects', 'Spatter', {
    size: 24,
    hardness: 0.7,
    spacing: 0.6,
    scattering: true,
    scatter: 2.2,
    count: 3,
    countJitter: 0.5,
    dynamics: true,
    sizeJitter: 0.8,
    transfer: true,
    opacityJitter: 0.4,
  }),
  preset('Special Effects', 'Confetti', {
    size: 18,
    hardness: 0.9,
    spacing: 1.2,
    roundness: 0.5,
    scattering: true,
    scatter: 3,
    bothAxes: true,
    count: 2,
    dynamics: true,
    sizeJitter: 0.6,
    angleJitter: 1,
    colorDynamics: true,
    hueJitter: 1,
    saturationJitter: 0.2,
  }),
  preset('Special Effects', 'Dry Bristle', {
    size: 30,
    hardness: 0.5,
    spacing: 0.08,
    roundness: 0.4,
    scattering: true,
    scatter: 0.15,
    count: 4,
    dynamics: true,
    angleJitter: 0.05,
    transfer: true,
    flowJitter: 0.7,
  }),
]

const KEY = 'dopame.brush.presets'

interface Stored {
  readonly name: string
  readonly settings: Partial<BrushSettings>
  readonly keepsSize: boolean
}

export function loadBrushPresets(): void {
  store.set({ userBrushes: loadUserPresets() })
}

const userPresets = persisted<BrushPreset[], readonly BrushPreset[]>(
  KEY,
  (v) => {
    if (!Array.isArray(v)) return []
    return v
      .filter((x): x is Stored => typeof x === 'object' && x !== null && typeof (x as Stored).name === 'string' && typeof (x as Stored).settings === 'object')
      .map((x, i) => ({
        id: `user/${i}/${x.name}`,
        name: x.name,
        group: 'My Brushes',
        settings: { ...BASE, ...x.settings },
        user: true,
        keepsSize: x.keepsSize !== false,
      }))
  },
  () => [],
  (presets): Stored[] => presets.filter((p) => p.user).map((p) => ({ name: p.name, settings: p.settings, keepsSize: p.keepsSize })),
)

function loadUserPresets(): BrushPreset[] {
  return userPresets.load()
}

export function saveUserPresets(presets: readonly BrushPreset[]): void {
  userPresets.save(presets)
}

function comparable(b: BrushSettings, size: boolean): string {
  const { pressureSize: _ps, pressureOpacity: _po, opacity: _o, ...rest } = b
  return JSON.stringify(size ? rest : { ...rest, size: 0 })
}

export function matches(p: BrushPreset, b: BrushSettings): boolean {
  return comparable(p.settings, p.keepsSize) === comparable(b, p.keepsSize)
}

export function appliedSettings(p: BrushPreset, current: BrushSettings): BrushSettings {
  return {
    ...p.settings,
    size: p.keepsSize ? p.settings.size : current.size,
    opacity: current.opacity,
    pressureSize: current.pressureSize,
    pressureOpacity: current.pressureOpacity,
  }
}

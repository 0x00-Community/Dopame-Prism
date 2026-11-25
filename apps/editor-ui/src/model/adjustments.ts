import { GRADIENT_TABLE, sampleGradient } from './gradient.ts'
import type { Adjustment, AdjustKind, LayerNode, WireColorStop } from './types.ts'

export const ADJUST_LABELS: Record<AdjustKind, string> = {
  invert: 'Invert',
  desaturate: 'Desaturate',
  threshold: 'Threshold',
  levels: 'Levels',
  hue_saturation: 'Hue/Saturation',
  curves: 'Curves',
  brightness_contrast: 'Brightness/Contrast',
  posterize: 'Posterize',
  exposure: 'Exposure',
  vibrance: 'Vibrance',
  color_balance: 'Color Balance',
  black_white: 'Black & White',
  gradient_map: 'Gradient Map',
  photo_filter: 'Photo Filter',
  channel_mixer: 'Channel Mixer',
  selective_color: 'Selective Color',
  replace_color: 'Replace Color',
}

export const LAYER_ADJUSTMENTS: readonly AdjustKind[] = [
  'brightness_contrast',
  'levels',
  'curves',
  'exposure',
  'vibrance',
  'hue_saturation',
  'color_balance',
  'black_white',
  'photo_filter',
  'channel_mixer',
  'invert',
  'posterize',
  'threshold',
  'gradient_map',
  'selective_color',
]

const IDENTITY_LUT: readonly number[] = Array.from({ length: 256 }, (_, i) => i)

export function defaultAdjustment(kind: AdjustKind): Adjustment {
  switch (kind) {
    case 'levels':
      return { kind, params: { in_black: 0, in_white: 255, gamma: 1, out_black: 0, out_white: 255 } }
    case 'curves':
      return { kind, params: {}, lut: IDENTITY_LUT, points: [[0, 0], [255, 255]] }
    case 'hue_saturation':
      return { kind, params: { hue: 0, saturation: 0, lightness: 0 } }
    case 'brightness_contrast':
      return { kind, params: { brightness: 0, contrast: 0 } }
    case 'posterize':
      return { kind, params: { levels: 4 } }
    case 'threshold':
      return { kind, params: { level: 128 } }
    case 'exposure':
      return { kind, params: { exposure: 0, offset: 0, gamma: 1 } }
    case 'vibrance':
      return { kind, params: { vibrance: 0, saturation: 0 } }
    case 'color_balance':
      return { kind, params: { ...Object.fromEntries(BALANCE_KEYS.map((k) => [k, 0])), preserve: 1 } }
    case 'black_white':
      return { kind, params: { reds: 40, yellows: 60, greens: 40, cyans: 60, blues: 20, magentas: 80 } }
    case 'gradient_map':
      return { kind, params: { from_r: 0, from_g: 0, from_b: 0, to_r: 255, to_g: 255, to_b: 255 } }
    case 'photo_filter':
      return { kind, params: { filter_r: 236, filter_g: 138, filter_b: 0, density: 25, preserve: 1 } }
    case 'channel_mixer':
      return { kind, params: { ...Object.fromEntries(MIXER_KEYS.map((k, i) => [k, i % 5 === 0 ? 100 : 0])), monochrome: 0 } }
    case 'selective_color':
      return { kind, params: { relative: 1 } }
    case 'replace_color':
      return { kind, params: { color_r: 0, color_g: 0, color_b: 0, fuzziness: 40, hue: 0, saturation: 0, lightness: 0 } }
    default:
      return { kind, params: {} }
  }
}

export const GRAYSCALE_MIXER: Adjustment = {
  kind: 'channel_mixer',
  params: { red_r: 30, red_g: 59, red_b: 11, red_c: 0, green_r: 30, green_g: 59, green_b: 11, green_c: 0, blue_r: 30, blue_g: 59, blue_b: 11, blue_c: 0, monochrome: 1 },
}

export function channelViewMixer(channel: 'red' | 'green' | 'blue'): Adjustment {
  const r = channel === 'red' ? 100 : 0
  const g = channel === 'green' ? 100 : 0
  const b = channel === 'blue' ? 100 : 0
  return {
    kind: 'channel_mixer',
    params: { red_r: r, red_g: g, red_b: b, red_c: 0, green_r: r, green_g: g, green_b: b, green_c: 0, blue_r: r, blue_g: g, blue_b: b, blue_c: 0, monochrome: 1 },
  }
}

export const MIXER_KEYS = ['red_r', 'red_g', 'red_b', 'red_c', 'green_r', 'green_g', 'green_b', 'green_c', 'blue_r', 'blue_g', 'blue_b', 'blue_c'] as const

export const SELECTIVE_RANGES = ['reds', 'yellows', 'greens', 'cyans', 'blues', 'magentas', 'whites', 'neutrals', 'blacks'] as const
export const SELECTIVE_KEYS = SELECTIVE_RANGES.flatMap((r) => (['c', 'm', 'y', 'k'] as const).map((i) => `${r}_${i}`))

export const BALANCE_KEYS = ['shadow_r', 'shadow_g', 'shadow_b', 'mid_r', 'mid_g', 'mid_b', 'high_r', 'high_g', 'high_b'] as const

export function colorBalanceTable(params: Readonly<Record<string, number>>): number[] {
  const a = 0.25
  const b = 0.333
  const scale = 0.7
  const clamp = (v: number) => Math.min(1, Math.max(0, v))
  const out = new Array<number>(768).fill(0)
  for (let l8 = 0; l8 < 256; l8++) {
    const l = l8 / 255
    const ws = clamp((l - b) / -a + 0.5) * scale
    const wm = clamp((l - b) / a + 0.5) * clamp((l + b - 1) / -a + 0.5) * scale
    const wh = clamp((l + b - 1) / a + 0.5) * scale
    for (let ch = 0; ch < 3; ch++) {
      const value = (k: number) => params[BALANCE_KEYS[k]!] ?? 0
      out[ch * 256 + l8] = (value(ch) * ws + value(3 + ch) * wm + value(6 + ch) * wh) / 100
    }
  }
  return out
}

export function adjustTable(adj: Adjustment): readonly number[] | null {
  if (adj.kind === 'curves') return adj.lut ?? null
  if (adj.kind === 'color_balance') return colorBalanceTable(adj.params)
  if (adj.kind === 'channel_mixer') return MIXER_KEYS.map((k, i) => (adj.params[k] ?? (i % 5 === 0 ? 100 : 0)) / 100)
  if (adj.kind === 'selective_color') return SELECTIVE_KEYS.map((k) => (adj.params[k] ?? 0) / 100)
  if (adj.kind === 'gradient_map' && adj.stops) return gradientMapTable(adj.stops)
  return null
}

function gradientMapTable(stops: readonly WireColorStop[]): number[] {
  const g = { colors: stops, opacities: [] }
  const out: number[] = []
  for (let i = 0; i < GRADIENT_TABLE; i++) {
    const c = sampleGradient(g, i / (GRADIENT_TABLE - 1))
    out.push(c[0] / 255, c[1] / 255, c[2] / 255)
  }
  return out
}

export function adjustArgs(adj: Adjustment): { readonly kind: AdjustKind; readonly lut?: readonly number[] } & Readonly<Record<string, unknown>> {
  return {
    kind: adj.kind,
    ...adj.params,
    ...(adj.lut ? { lut: adj.lut } : {}),
    ...(adj.points ? { points: adj.points } : {}),
    ...(adj.stops ? { stops: adj.stops } : {}),
  }
}

export function adjustmentOf(node: LayerNode): Adjustment | null {
  const wire = node.adjustment
  if (!wire) return null
  const params: Record<string, number> = {}
  for (const [key, value] of Object.entries(wire)) if (typeof value === 'number') params[key] = value
  const points = Array.isArray(wire.points) ? (wire.points as Array<[number, number]>) : undefined
  const stops = Array.isArray(wire.stops) ? (wire.stops as WireColorStop[]) : undefined
  return { kind: wire.kind, params, ...(wire.lut ? { lut: wire.lut } : {}), ...(points ? { points } : {}), ...(stops ? { stops } : {}) }
}

import { GRADIENT_TABLE, sampleGradient } from './gradient.ts'
import type { Adjustment, AdjustKind, ChannelCurve, LayerNode, ToneChannel, WireColorStop } from './types.ts'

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

export const TONE_CHANNELS: readonly ToneChannel[] = ['red', 'green', 'blue']

export const HUE_RANGES = ['reds', 'yellows', 'greens', 'cyans', 'blues', 'magentas'] as const
export type HueRangeName = (typeof HUE_RANGES)[number]
export const RANGE_ENDS = ['from', 'start', 'end', 'to'] as const
export const HUE_RANGE_DEFAULTS: Readonly<Record<HueRangeName, readonly [number, number, number, number]>> = {
  reds: [315, 345, 15, 45],
  yellows: [15, 45, 75, 105],
  greens: [75, 105, 135, 165],
  cyans: [135, 165, 195, 225],
  blues: [195, 225, 255, 285],
  magentas: [255, 285, 315, 345],
}
export function autoClip(h: ArrayLike<number>, clip = 0.001): [number, number] {
  let total = 0
  for (let i = 0; i < 256; i++) total += h[i] ?? 0
  if (total === 0) return [0, 255]
  const cut = total * clip
  let lo = 0
  let acc = 0
  for (; lo < 255; lo++) {
    acc += h[lo] ?? 0
    if (acc > cut) break
  }
  let hi = 255
  acc = 0
  for (; hi > 0; hi--) {
    acc += h[hi] ?? 0
    if (acc > cut) break
  }
  return [lo, Math.max(hi, lo)]
}

export const TINT_DEFAULT: readonly [number, number, number] = [225, 211, 179]

const wrap360 = (v: number) => ((Math.round(v) % 360) + 360) % 360

export function rangeBounds(params: Readonly<Record<string, number>>, range: HueRangeName): [number, number, number, number] {
  const d = HUE_RANGE_DEFAULTS[range]
  return [0, 1, 2, 3].map((i) => params[`${range}_${RANGE_ENDS[i]}`] ?? d[i]!) as [number, number, number, number]
}

function rangeConsts(b: readonly number[]): [number, number, number, number] {
  const a = wrap360(b[0]!)
  const lo = wrap360(b[1]! - a)
  const mid = Math.max(wrap360(b[2]! - a), lo)
  return [a, lo, mid, Math.max(wrap360(b[3]! - a), mid)]
}

export function hueRangeWeight(bounds: readonly number[], hue: number): number {
  const [a, lo, mid, hi] = rangeConsts(bounds)
  let t = hue - a
  if (t < 0) t += 360
  if (t <= lo) return lo <= 0 ? 1 : t / lo
  if (t <= mid) return 1
  if (t <= hi) return hi <= mid ? 1 : (hi - t) / (hi - mid)
  return 0
}

export function hueRangesActive(params: Readonly<Record<string, number>>): boolean {
  if ((params.colorize ?? 0) !== 0) return false
  return HUE_RANGES.some((r) => (params[`${r}_hue`] ?? 0) !== 0 || (params[`${r}_saturation`] ?? 0) !== 0 || (params[`${r}_lightness`] ?? 0) !== 0)
}

function hueRangeTable(params: Readonly<Record<string, number>>): number[] {
  return HUE_RANGES.flatMap((r) => [...rangeConsts(rangeBounds(params, r)), params[`${r}_hue`] ?? 0, (params[`${r}_saturation`] ?? 0) / 100, (params[`${r}_lightness`] ?? 0) / 100])
}

export interface LevelsRecord {
  readonly in_black: number
  readonly in_white: number
  readonly gamma: number
  readonly out_black: number
  readonly out_white: number
}

export const LEVELS_IDENTITY: LevelsRecord = { in_black: 0, in_white: 255, gamma: 1, out_black: 0, out_white: 255 }
const LEVELS_KEYS = ['in_black', 'in_white', 'gamma', 'out_black', 'out_white'] as const

export function levelsRecord(params: Readonly<Record<string, number>>, channel: ToneChannel | null): LevelsRecord {
  const key = (k: string) => (channel ? `${channel}_${k}` : k)
  return Object.fromEntries(LEVELS_KEYS.map((k) => [k, params[key(k)] ?? LEVELS_IDENTITY[k]])) as unknown as LevelsRecord
}

export function levelsParams(params: Readonly<Record<string, number>>, channel: ToneChannel | null, rec: LevelsRecord): Record<string, number> {
  const key = (k: string) => (channel ? `${channel}_${k}` : k)
  const next: Record<string, number> = { ...params }
  const identity = LEVELS_KEYS.every((k) => rec[k] === LEVELS_IDENTITY[k])
  for (const k of LEVELS_KEYS) {
    if (channel && identity) delete next[key(k)]
    else next[key(k)] = rec[k]
  }
  return next
}

// The gamma stage of Levels on [0, 1], the same curve as the Worker's levels_gamma: above gamma 1.45 a quadratic toe
// below 32/255 meets the power curve with the same value and slope (native.md §6.116).
const LEVELS_TOE_END = 32 / 255

// The toe is on when the gamma in hundredths is above 1.45, the Worker's test, so both take the same branch.
function levelsGamma(t: number, gamma: number): number {
  if (t <= 0) return 0
  const invGamma = 1 / gamma
  if (Math.round(gamma * 100) > 145 && t < LEVELS_TOE_END) {
    const p = Math.pow(LEVELS_TOE_END, invGamma)
    const c = (p * (1 - invGamma)) / (LEVELS_TOE_END * LEVELS_TOE_END)
    const s0 = (p * (2 - invGamma)) / LEVELS_TOE_END
    return s0 * t - c * t * t
  }
  return Math.pow(t, invGamma)
}

// Photoshop's 8-bit Levels: a whole level after each of the input range, the gamma and the output range, the same
// integer rule as the Worker's levels_byte.
function levelsByte(r: LevelsRecord, v: number): number {
  const span = r.in_white - r.in_black
  let a = 0
  if (span <= 0) a = v >= r.in_white ? 255 : 0
  else if (v >= r.in_white) a = 255
  else if (v > r.in_black) a = Math.floor(((v - r.in_black) * 510 + span) / (2 * span))
  const b = Math.floor(255 * levelsGamma(a / 255, r.gamma) + 0.5)
  return Math.min(255, Math.max(0, Math.floor(r.out_black + ((r.out_white - r.out_black) * b) / 255 + 0.5)))
}

export function levelsTable(params: Readonly<Record<string, number>>): number[] {
  const master = levelsRecord(params, null)
  const out: number[] = []
  for (const ch of TONE_CHANNELS) {
    const rec = levelsRecord(params, ch)
    const identity = LEVELS_KEYS.every((k) => rec[k] === LEVELS_IDENTITY[k])
    for (let v = 0; v < 256; v++) out.push(levelsByte(master, identity ? v : levelsByte(rec, v)) / 255)
  }
  return out
}

export function curvesTable(adj: Adjustment): number[] {
  const master = adj.lut ?? IDENTITY_LUT
  const out: number[] = []
  for (const ch of TONE_CHANNELS) {
    const own = adj.curves?.[ch]?.lut
    for (let v = 0; v < 256; v++) out.push(master[own ? own[v]! : v]!)
  }
  return out
}

export function adjustTable(adj: Adjustment): readonly number[] | null {
  if (adj.kind === 'curves') return curvesTable(adj)
  if (adj.kind === 'levels') return levelsTable(adj.params)
  if (adj.kind === 'hue_saturation') return hueRangesActive(adj.params) ? hueRangeTable(adj.params) : null
  if (adj.kind === 'black_white') {
    if ((adj.params.tint ?? 0) === 0) return null
    return [(adj.params.tint_r ?? TINT_DEFAULT[0]) / 255, (adj.params.tint_g ?? TINT_DEFAULT[1]) / 255, (adj.params.tint_b ?? TINT_DEFAULT[2]) / 255]
  }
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
    ...Object.fromEntries(
      TONE_CHANNELS.flatMap((ch) => {
        const c = adj.curves?.[ch]
        return c ? [[`lut_${ch}`, c.lut], ...(c.points ? [[`points_${ch}`, c.points]] : [])] : []
      }),
    ),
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
  const curves: Partial<Record<ToneChannel, ChannelCurve>> = {}
  for (const ch of TONE_CHANNELS) {
    const lut = wire[`lut_${ch}`]
    const pts = wire[`points_${ch}`]
    if (Array.isArray(lut)) curves[ch] = { lut: lut as number[], ...(Array.isArray(pts) ? { points: pts as Array<[number, number]> } : {}) }
  }
  const hasCurves = Object.keys(curves).length > 0
  return {
    kind: wire.kind,
    params,
    ...(wire.lut ? { lut: wire.lut } : {}),
    ...(points ? { points } : {}),
    ...(hasCurves ? { curves } : {}),
    ...(stops ? { stops } : {}),
  }
}

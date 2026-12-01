import type { GradientInterpolation, Rgb3 } from './types.ts'

export type { GradientInterpolation }

export type GradientKind = 'linear' | 'radial' | 'angle' | 'reflected' | 'diamond'

export const GRADIENT_KINDS: ReadonlyArray<readonly [GradientKind, string]> = [
  ['linear', 'Linear Gradient'],
  ['radial', 'Radial Gradient'],
  ['angle', 'Angle Gradient'],
  ['reflected', 'Reflected Gradient'],
  ['diamond', 'Diamond Gradient'],
]

export const GRADIENT_INTERPOLATIONS: ReadonlyArray<{ readonly id: GradientInterpolation; readonly label: string }> = [
  { id: 'perceptual', label: 'Perceptual' },
  { id: 'linear', label: 'Linear' },
  { id: 'classic', label: 'Classic' },
]

export const isInterpolation = (v: unknown): v is GradientInterpolation => v === 'perceptual' || v === 'linear' || v === 'classic'

const srgbDecode = (v: number): number => (v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4))

function srgbEncode(v: number): number {
  const c = Math.min(Math.max(v, 0), 1)
  return c <= 0.0031308 ? c * 12.92 : 1.055 * Math.pow(c, 1 / 2.4) - 0.055
}

export function toGradientSpace(method: GradientInterpolation, rgb: readonly number[]): [number, number, number] {
  const [r0 = 0, g0 = 0, b0 = 0] = rgb
  if (method === 'classic') return [r0, g0, b0]
  const r = srgbDecode(r0)
  const g = srgbDecode(g0)
  const b = srgbDecode(b0)
  if (method === 'linear') return [r, g, b]
  const l = Math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b)
  const m = Math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b)
  const s = Math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b)
  return [
    0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s,
    1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s,
    0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s,
  ]
}

export function fromGradientSpace(method: GradientInterpolation, v: readonly number[]): [number, number, number] {
  const [a = 0, b = 0, c = 0] = v
  if (method === 'classic') return [Math.min(Math.max(a, 0), 1), Math.min(Math.max(b, 0), 1), Math.min(Math.max(c, 0), 1)]
  let lin: [number, number, number] = [a, b, c]
  if (method === 'perceptual') {
    const l = (a + 0.3963377774 * b + 0.2158037573 * c) ** 3
    const m = (a - 0.1055613458 * b - 0.0638541728 * c) ** 3
    const s = (a - 0.0894841775 * b - 1.291485548 * c) ** 3
    lin = [
      4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
      -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
      -0.0041960863 * l - 0.7034186147 * m + 1.707614701 * s,
    ]
  }
  return [srgbEncode(lin[0]), srgbEncode(lin[1]), srgbEncode(lin[2])]
}

export type StopColor = Rgb3 | 'fg' | 'bg'

export interface ColorStop {
  readonly at: number
  readonly mid: number
  readonly color: StopColor
}

export interface OpacityStop {
  readonly at: number
  readonly mid: number
  readonly opacity: number
}

export interface GradientDef {
  readonly name: string
  readonly colors: readonly ColorStop[]
  readonly opacities: readonly OpacityStop[]
}

export type Stop = readonly [number, number, number, number]

const OPAQUE: readonly OpacityStop[] = [
  { at: 0, mid: 0.5, opacity: 1 },
  { at: 1, mid: 0.5, opacity: 1 },
]

const even = (name: string, colors: readonly StopColor[], opacities: readonly OpacityStop[] = OPAQUE): GradientDef => ({
  name,
  colors: colors.map((color, i) => ({ at: i / (colors.length - 1), mid: 0.5, color })),
  opacities,
})

export const GRADIENT_PRESETS: readonly GradientDef[] = [
  even('Foreground to Background', ['fg', 'bg']),
  even('Foreground to Transparent', ['fg', 'fg'], [
    { at: 0, mid: 0.5, opacity: 1 },
    { at: 1, mid: 0.5, opacity: 0 },
  ]),
  even('Black, White', [
    [0, 0, 0],
    [255, 255, 255],
  ]),
  even('Spectrum', [
    [255, 0, 0],
    [255, 255, 0],
    [0, 255, 0],
    [0, 255, 255],
    [0, 0, 255],
    [255, 0, 255],
    [255, 0, 0],
  ]),
  even('Violet, Orange', [
    [41, 10, 89],
    [255, 124, 0],
  ]),
  even('Blue, Red, Yellow', [
    [10, 0, 178],
    [255, 0, 0],
    [255, 252, 0],
  ]),
  {
    name: 'Copper',
    colors: [
      { at: 0, mid: 0.5, color: [151, 70, 26] },
      { at: 0.3, mid: 0.5, color: [251, 216, 197] },
      { at: 0.83, mid: 0.5, color: [108, 46, 22] },
      { at: 1, mid: 0.5, color: [239, 219, 205] },
    ],
    opacities: OPAQUE,
  },
  {
    name: 'Chrome',
    colors: [
      { at: 0, mid: 0.5, color: [41, 137, 204] },
      { at: 0.5, mid: 0.5, color: [255, 255, 255] },
      { at: 0.52, mid: 0.5, color: [144, 106, 0] },
      { at: 0.64, mid: 0.5, color: [217, 159, 0] },
      { at: 1, mid: 0.5, color: [255, 255, 255] },
    ],
    opacities: OPAQUE,
  },
  {
    name: 'Transparent Rainbow',
    colors: even('', [
      [255, 0, 0],
      [255, 255, 0],
      [0, 255, 0],
      [0, 255, 255],
      [0, 0, 255],
      [255, 0, 255],
    ]).colors,
    opacities: [
      { at: 0, mid: 0.5, opacity: 0 },
      { at: 0.15, mid: 0.5, opacity: 1 },
      { at: 0.85, mid: 0.5, opacity: 1 },
      { at: 1, mid: 0.5, opacity: 0 },
    ],
  },
]

export const DEFAULT_GRADIENT = GRADIENT_PRESETS[0]!

export const GRADIENT_TABLE = 4096

export interface ResolvedGradient {
  readonly colors: ReadonlyArray<{ readonly at: number; readonly mid: number; readonly color: Rgb3 }>
  readonly opacities: readonly OpacityStop[]
}

const byAt = <T extends { at: number }>(a: T, b: T): number => a.at - b.at

export function flip<T extends { at: number; mid: number }>(stops: readonly T[]): T[] {
  const sorted = [...stops].sort(byAt).reverse()
  return sorted.map((s, i) => ({ ...s, at: 1 - s.at, mid: i + 1 < sorted.length ? 1 - sorted[i + 1]!.mid : 0.5 }))
}

export function resolveGradient(def: GradientDef, reverse: boolean, fg: Rgb3, bg: Rgb3): ResolvedGradient {
  const colorOf = (c: StopColor): Rgb3 => (c === 'fg' ? fg : c === 'bg' ? bg : c)
  const colors = (reverse ? flip(def.colors) : [...def.colors].sort(byAt)).map((s) => ({ at: s.at, mid: s.mid, color: colorOf(s.color) }))
  const opacities = reverse ? flip(def.opacities) : [...def.opacities].sort(byAt)
  return { colors, opacities }
}

function midU(u: number, mid: number): number {
  const m = Math.min(0.95, Math.max(0.05, mid))
  return u < m ? (0.5 * u) / m : 0.5 + (0.5 * (u - m)) / (1 - m)
}

function sampleStops<T extends { at: number; mid: number }>(stops: readonly T[], t: number, value: (s: T) => readonly number[]): number[] {
  if (stops.length === 0) return []
  const first = stops[0]!
  const last = stops[stops.length - 1]!
  if (t <= first.at || stops.length === 1) return [...value(first)]
  if (t >= last.at) return [...value(last)]
  let i = 0
  while (i + 2 < stops.length && t >= stops[i + 1]!.at) i++
  const a = stops[i]!
  const b = stops[i + 1]!
  const span = b.at - a.at
  const u = span > 0 ? midU((t - a.at) / span, a.mid) : 1
  const va = value(a)
  const vb = value(b)
  return va.map((v, c) => v + (vb[c]! - v) * u)
}

export function sampleGradient(g: ResolvedGradient, t: number, method: GradientInterpolation = 'classic'): Stop {
  const [a] = sampleStops(g.opacities, t, (s) => [s.opacity])
  if (method === 'classic') {
    const [r, gr, b] = sampleStops(g.colors, t, (s) => s.color)
    return [r ?? 0, gr ?? 0, b ?? 0, (a ?? 1) * 255]
  }
  const v = sampleStops(g.colors, t, (s) => toGradientSpace(method, [s.color[0] / 255, s.color[1] / 255, s.color[2] / 255]))
  if (v.length === 0) return [0, 0, 0, (a ?? 1) * 255]
  const [r, gr, b] = fromGradientSpace(method, v)
  return [r * 255, gr * 255, b * 255, (a ?? 1) * 255]
}

export function gradientTable(g: ResolvedGradient, method: GradientInterpolation = 'classic', size = GRADIENT_TABLE): number[] {
  const out: number[] = new Array(size * 4)
  if (method === 'classic' || g.colors.length === 0) {
    for (let i = 0; i < size; i++) {
      const c = sampleGradient(g, i / (size - 1))
      out[i * 4] = c[0] / 255
      out[i * 4 + 1] = c[1] / 255
      out[i * 4 + 2] = c[2] / 255
      out[i * 4 + 3] = c[3] / 255
    }
    return out
  }
  const spaced = g.colors.map((s) => ({ at: s.at, mid: s.mid, v: toGradientSpace(method, [s.color[0] / 255, s.color[1] / 255, s.color[2] / 255]) }))
  for (let i = 0; i < size; i++) {
    const t = i / (size - 1)
    const [r, gr, b] = fromGradientSpace(method, sampleStops(spaced, t, (s) => s.v))
    const [a] = sampleStops(g.opacities, t, (s) => [s.opacity])
    out[i * 4] = r
    out[i * 4 + 1] = gr
    out[i * 4 + 2] = b
    out[i * 4 + 3] = a ?? 1
  }
  return out
}

export function isSimple(g: ResolvedGradient): boolean {
  const two = <T extends { at: number; mid: number }>(s: readonly T[]) => s.length === 2 && s[0]!.at === 0 && s[1]!.at === 1 && s[0]!.mid === 0.5
  return two(g.colors) && two(g.opacities)
}

export type GradientWire = (
  | { readonly from: Stop; readonly to: Stop }
  | {
      readonly stops: ReadonlyArray<{ readonly at: number; readonly mid: number; readonly color: Rgb3 }>
      readonly opacity_stops: ReadonlyArray<{ readonly at: number; readonly mid: number; readonly opacity: number }>
    }
) & { readonly interpolation?: GradientInterpolation }

export function gradientWire(def: GradientDef, reverse: boolean, fg: Rgb3, bg: Rgb3, method: GradientInterpolation = 'classic'): GradientWire {
  const g = resolveGradient(def, reverse, fg, bg)
  const how = method === 'classic' ? {} : { interpolation: method }
  if (isSimple(g)) {
    const alpha = (o: number) => Math.round(o * 255)
    const [c0, c1] = [g.colors[0]!.color, g.colors[1]!.color]
    return { from: [c0[0], c0[1], c0[2], alpha(g.opacities[0]!.opacity)], to: [c1[0], c1[1], c1[2], alpha(g.opacities[1]!.opacity)], ...how }
  }
  return {
    stops: g.colors.map((s) => ({ at: s.at, mid: s.mid, color: s.color })),
    opacity_stops: g.opacities.map((s) => ({ at: s.at, mid: s.mid, opacity: s.opacity })),
    ...how,
  }
}

export function twoStop(from: Stop, to: Stop): ResolvedGradient {
  return {
    colors: [
      { at: 0, mid: 0.5, color: [from[0], from[1], from[2]] },
      { at: 1, mid: 0.5, color: [to[0], to[1], to[2]] },
    ],
    opacities: [
      { at: 0, mid: 0.5, opacity: from[3] / 255 },
      { at: 1, mid: 0.5, opacity: to[3] / 255 },
    ],
  }
}

export function gradientT(kind: GradientKind, qx: number, qy: number, dx: number, dy: number): number {
  const len2 = dx * dx + dy * dy
  let t: number
  switch (kind) {
    case 'radial':
      t = Math.hypot(qx, qy) / Math.sqrt(len2)
      break
    case 'angle': {
      let a = Math.atan2(-qy, qx) - Math.atan2(-dy, dx)
      if (a < 0) a += 2 * Math.PI
      if (a >= 2 * Math.PI) a -= 2 * Math.PI
      t = a / (2 * Math.PI)
      break
    }
    case 'reflected':
      t = Math.abs(qx * dx + qy * dy) / len2
      break
    case 'diamond':
      t = (Math.abs(qx * dx + qy * dy) + Math.abs(qx * dy - qy * dx)) / len2
      break
    default:
      t = (qx * dx + qy * dy) / len2
  }
  return Math.min(Math.max(t, 0), 1)
}

export function gradientSwatch(w: number, h: number, g: ResolvedGradient, kind: GradientKind | null, method: GradientInterpolation = 'classic'): Uint8ClampedArray {
  const data = new Uint8ClampedArray(w * h * 4)
  const centred = kind !== null && kind !== 'linear'
  const ax = centred ? w / 2 : 0
  const ay = h / 2
  const dx = centred ? w / 2 : w
  const dy = 0
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const t = gradientT(kind ?? 'linear', x + 0.5 - ax, y + 0.5 - ay, dx, dy)
      const c = sampleGradient(g, t, method)
      const a = c[3] / 255
      const check = ((x >> 2) + (y >> 2)) % 2 === 0 ? 255 : 204
      const i = (y * w + x) * 4
      for (let k = 0; k < 3; k++) data[i + k] = c[k]! * a + check * (1 - a)
      data[i + 3] = 255
    }
  }
  return data
}

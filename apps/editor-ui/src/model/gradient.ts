import type { Rgb3 } from './types.ts'

export type GradientKind = 'linear' | 'radial' | 'angle' | 'reflected' | 'diamond'

export const GRADIENT_KINDS: ReadonlyArray<readonly [GradientKind, string]> = [
  ['linear', 'Linear Gradient'],
  ['radial', 'Radial Gradient'],
  ['angle', 'Angle Gradient'],
  ['reflected', 'Reflected Gradient'],
  ['diamond', 'Diamond Gradient'],
]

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

export function sampleGradient(g: ResolvedGradient, t: number): Stop {
  const [r, gr, b] = sampleStops(g.colors, t, (s) => s.color)
  const [a] = sampleStops(g.opacities, t, (s) => [s.opacity])
  return [r ?? 0, gr ?? 0, b ?? 0, (a ?? 1) * 255]
}

export function isSimple(g: ResolvedGradient): boolean {
  const two = <T extends { at: number; mid: number }>(s: readonly T[]) => s.length === 2 && s[0]!.at === 0 && s[1]!.at === 1 && s[0]!.mid === 0.5
  return two(g.colors) && two(g.opacities)
}

export type GradientWire =
  | { readonly from: Stop; readonly to: Stop }
  | {
      readonly stops: ReadonlyArray<{ readonly at: number; readonly mid: number; readonly color: Rgb3 }>
      readonly opacity_stops: ReadonlyArray<{ readonly at: number; readonly mid: number; readonly opacity: number }>
    }

export function gradientWire(def: GradientDef, reverse: boolean, fg: Rgb3, bg: Rgb3): GradientWire {
  const g = resolveGradient(def, reverse, fg, bg)
  if (isSimple(g)) {
    const alpha = (o: number) => Math.round(o * 255)
    const [c0, c1] = [g.colors[0]!.color, g.colors[1]!.color]
    return { from: [c0[0], c0[1], c0[2], alpha(g.opacities[0]!.opacity)], to: [c1[0], c1[1], c1[2], alpha(g.opacities[1]!.opacity)] }
  }
  return {
    stops: g.colors.map((s) => ({ at: s.at, mid: s.mid, color: s.color })),
    opacity_stops: g.opacities.map((s) => ({ at: s.at, mid: s.mid, opacity: s.opacity })),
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

export function gradientSwatch(w: number, h: number, g: ResolvedGradient, kind: GradientKind | null): Uint8ClampedArray {
  const data = new Uint8ClampedArray(w * h * 4)
  const centred = kind !== null && kind !== 'linear'
  const ax = centred ? w / 2 : 0
  const ay = h / 2
  const dx = centred ? w / 2 : w
  const dy = 0
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const t = gradientT(kind ?? 'linear', x + 0.5 - ax, y + 0.5 - ay, dx, dy)
      const c = sampleGradient(g, t)
      const a = c[3] / 255
      const check = ((x >> 2) + (y >> 2)) % 2 === 0 ? 255 : 204
      const i = (y * w + x) * 4
      for (let k = 0; k < 3; k++) data[i + k] = c[k]! * a + check * (1 - a)
      data[i + 3] = 255
    }
  }
  return data
}

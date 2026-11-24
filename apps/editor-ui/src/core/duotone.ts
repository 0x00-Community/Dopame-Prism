import type { Rgb3, WireColorStop } from './types.ts'

export interface DuotoneInk {
  readonly name: string
  readonly color: Rgb3
  readonly curve: readonly number[]
}

export const DUOTONE_TINTS = [0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 95, 100] as const
export const LINEAR_CURVE: readonly number[] = DUOTONE_TINTS
const STOPS = 33

export const DUOTONE_TYPES = ['Monotone', 'Duotone', 'Tritone', 'Quadtone'] as const

export function duotoneTypeName(count: number): string {
  return DUOTONE_TYPES[Math.max(0, Math.min(3, count - 1))]!
}

export const DUOTONE_PRESETS: readonly { readonly name: string; readonly inks: readonly DuotoneInk[] }[] = [
  { name: 'Black 100', inks: [{ name: 'Black', color: [0, 0, 0], curve: LINEAR_CURVE }] },
  {
    name: 'Sepia Duotone',
    inks: [
      { name: 'Black', color: [0, 0, 0], curve: [0, 2, 5, 12, 20, 29, 39, 50, 61, 72, 84, 91, 100] },
      { name: 'Warm Brown', color: [173, 116, 62], curve: [0, 6, 12, 24, 35, 46, 56, 65, 73, 80, 86, 88, 90] },
    ],
  },
  {
    name: 'Cool Blue Duotone',
    inks: [
      { name: 'Black', color: [0, 0, 0], curve: [0, 2, 5, 12, 20, 29, 39, 50, 61, 72, 84, 91, 100] },
      { name: 'Blue', color: [38, 94, 170], curve: [0, 6, 12, 24, 35, 46, 56, 65, 73, 80, 86, 88, 90] },
    ],
  },
  {
    name: 'Warm Tritone',
    inks: [
      { name: 'Black', color: [0, 0, 0], curve: [0, 1, 3, 9, 16, 25, 35, 46, 58, 70, 83, 91, 100] },
      { name: 'Orange', color: [232, 140, 46], curve: [0, 5, 10, 20, 29, 37, 44, 50, 54, 57, 58, 58, 58] },
      { name: 'Yellow', color: [250, 222, 120], curve: [0, 8, 15, 27, 36, 42, 46, 48, 48, 47, 45, 44, 43] },
    ],
  },
  {
    name: 'Quadtone Neutral',
    inks: [
      { name: 'Black', color: [0, 0, 0], curve: [0, 1, 3, 9, 16, 25, 35, 46, 58, 70, 83, 91, 100] },
      { name: 'Warm Gray', color: [150, 140, 128], curve: [0, 4, 8, 17, 26, 34, 42, 49, 55, 60, 64, 66, 67] },
      { name: 'Cool Gray', color: [130, 140, 150], curve: [0, 3, 6, 13, 20, 27, 33, 39, 44, 48, 51, 52, 53] },
      { name: 'Light Gray', color: [210, 210, 206], curve: [0, 6, 12, 22, 30, 36, 40, 42, 42, 41, 39, 38, 37] },
    ],
  },
]

function coverage(curve: readonly number[], tint: number): number {
  for (let i = 1; i < DUOTONE_TINTS.length; i++) {
    if (tint <= DUOTONE_TINTS[i]!) {
      const u = (tint - DUOTONE_TINTS[i - 1]!) / (DUOTONE_TINTS[i]! - DUOTONE_TINTS[i - 1]!)
      return (curve[i - 1]! + (curve[i]! - curve[i - 1]!) * u) / 100
    }
  }
  return curve[curve.length - 1]! / 100
}

export function duotoneColor(inks: readonly DuotoneInk[], gray: number): [number, number, number] {
  const tint = Math.max(0, Math.min(100, ((255 - gray) / 255) * 100))
  const out: [number, number, number] = [1, 1, 1]
  for (const ink of inks) {
    const k = coverage(ink.curve, tint)
    for (let c = 0; c < 3; c++) out[c] = out[c]! * (1 - k * (1 - ink.color[c]! / 255))
  }
  return [out[0] * 255, out[1] * 255, out[2] * 255]
}

export function duotoneStops(inks: readonly DuotoneInk[]): WireColorStop[] {
  const stops: WireColorStop[] = []
  for (let i = 0; i < STOPS; i++) {
    const at = i / (STOPS - 1)
    const c = duotoneColor(inks, at * 255)
    stops.push({ at, mid: 0.5, color: [Math.round(c[0]), Math.round(c[1]), Math.round(c[2])] })
  }
  return stops
}

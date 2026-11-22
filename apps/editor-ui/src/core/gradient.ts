// Gradient tool types and presets (protocol §5.2). The t formulas mirror the
// worker's gradient.apply so the options-bar thumbnails show what a drag paints.

import type { Rgb3 } from './types.ts'

export type GradientKind = 'linear' | 'radial' | 'angle' | 'reflected' | 'diamond'

export const GRADIENT_KINDS: ReadonlyArray<readonly [GradientKind, string]> = [
  ['linear', 'Linear Gradient'],
  ['radial', 'Radial Gradient'],
  ['angle', 'Angle Gradient'],
  ['reflected', 'Reflected Gradient'],
  ['diamond', 'Diamond Gradient'],
]

export type GradientPreset = 'fg-bg' | 'fg-transparent' | 'black-white'

export const GRADIENT_PRESETS: ReadonlyArray<readonly [GradientPreset, string]> = [
  ['fg-bg', 'Foreground to Background'],
  ['fg-transparent', 'Foreground to Transparent'],
  ['black-white', 'Black, White'],
]

export type Stop = readonly [number, number, number, number]

// The two stops a preset resolves to for the current colors; Reverse swaps them.
export function gradientStops(preset: GradientPreset, reverse: boolean, fg: Rgb3, bg: Rgb3): readonly [Stop, Stop] {
  const stops: readonly [Stop, Stop] =
    preset === 'fg-transparent'
      ? [[...fg, 255], [...fg, 0]]
      : preset === 'black-white'
        ? [[0, 0, 0, 255], [255, 255, 255, 255]]
        : [[...fg, 255], [...bg, 255]]
  return reverse ? [stops[1], stops[0]] : stops
}

// t at offset (qx, qy) from the start point for a drag vector (dx, dy).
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

// RGBA pixels of a w x h swatch, composited over a light checkerboard so a
// transparent stop reads as transparent. With `kind` the swatch shows that
// type dragged from the centre (Linear and Reflected from the left / centre).
export function gradientSwatch(w: number, h: number, from: Stop, to: Stop, kind: GradientKind | null): Uint8ClampedArray {
  const data = new Uint8ClampedArray(w * h * 4)
  const centred = kind !== null && kind !== 'linear'
  const ax = centred ? w / 2 : 0
  const ay = h / 2
  const dx = centred ? w / 2 : w
  const dy = 0
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const t = gradientT(kind ?? 'linear', x + 0.5 - ax, y + 0.5 - ay, dx, dy)
      const a = (from[3] + (to[3] - from[3]) * t) / 255
      const check = ((x >> 2) + (y >> 2)) % 2 === 0 ? 255 : 204
      const i = (y * w + x) * 4
      for (let c = 0; c < 3; c++) {
        const g = from[c]! + (to[c]! - from[c]!) * t
        data[i + c] = g * a + check * (1 - a)
      }
      data[i + 3] = 255
    }
  }
  return data
}

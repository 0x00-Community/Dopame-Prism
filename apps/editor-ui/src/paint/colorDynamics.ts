import { hsvToRgb, rgbToHsv } from '../model/color.ts'

export interface ColorDynamics {
  readonly fgBgJitter: number
  readonly hueJitter: number
  readonly saturationJitter: number
  readonly brightnessJitter: number
  readonly purity: number
}

type Rgb = readonly [number, number, number]

export function jitterColor(fg: Rgb, bg: Rgb, d: ColorDynamics, random: () => number = Math.random): [number, number, number] {
  const t = d.fgBgJitter * random()
  const mixed: Rgb = [Math.round(fg[0] + (bg[0] - fg[0]) * t), Math.round(fg[1] + (bg[1] - fg[1]) * t), Math.round(fg[2] + (bg[2] - fg[2]) * t)]
  const [h, s, v] = rgbToHsv(mixed)
  const clamp = (x: number) => Math.min(1, Math.max(0, x))
  const hue = h + (random() * 2 - 1) * d.hueJitter * 180
  const sat = clamp(clamp(s + (random() * 2 - 1) * d.saturationJitter) + d.purity * (d.purity > 0 ? 1 - s : s))
  const val = clamp(v + (random() * 2 - 1) * d.brightnessJitter)
  const [r, g, b] = hsvToRgb(hue, sat, val)
  return [r, g, b]
}

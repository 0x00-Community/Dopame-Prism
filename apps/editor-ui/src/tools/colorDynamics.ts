export interface ColorDynamics {
  readonly fgBgJitter: number
  readonly hueJitter: number
  readonly saturationJitter: number
  readonly brightnessJitter: number
  readonly purity: number
}

type Rgb = readonly [number, number, number]

function toHsb([r, g, b]: Rgb): [number, number, number] {
  const max = Math.max(r, g, b)
  const min = Math.min(r, g, b)
  const d = max - min
  let h = 0
  if (d > 0) {
    if (max === r) h = ((g - b) / d) % 6
    else if (max === g) h = (b - r) / d + 2
    else h = (r - g) / d + 4
    h *= 60
    if (h < 0) h += 360
  }
  return [h, max === 0 ? 0 : d / max, max / 255]
}

function fromHsb(h: number, s: number, v: number): [number, number, number] {
  const c = v * s
  const hp = (((h % 360) + 360) % 360) / 60
  const x = c * (1 - Math.abs((hp % 2) - 1))
  const [r, g, b] = hp < 1 ? [c, x, 0] : hp < 2 ? [x, c, 0] : hp < 3 ? [0, c, x] : hp < 4 ? [0, x, c] : hp < 5 ? [x, 0, c] : [c, 0, x]
  const m = v - c
  return [Math.round((r + m) * 255), Math.round((g + m) * 255), Math.round((b + m) * 255)]
}

export function jitterColor(fg: Rgb, bg: Rgb, d: ColorDynamics, random: () => number = Math.random): [number, number, number] {
  const t = d.fgBgJitter * random()
  const mixed: Rgb = [fg[0] + (bg[0] - fg[0]) * t, fg[1] + (bg[1] - fg[1]) * t, fg[2] + (bg[2] - fg[2]) * t]
  const [h, s, v] = toHsb(mixed)
  const clamp = (x: number) => Math.min(1, Math.max(0, x))
  const hue = h + (random() * 2 - 1) * d.hueJitter * 180
  const sat = clamp(clamp(s + (random() * 2 - 1) * d.saturationJitter) + d.purity * (d.purity > 0 ? 1 - s : s))
  const val = clamp(v + (random() * 2 - 1) * d.brightnessJitter)
  return fromHsb(hue, sat, val)
}

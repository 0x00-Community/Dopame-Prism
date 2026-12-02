import type { Rgb } from './types.ts'

export function rgbToHex(c: readonly number[]): string {
  return '#' + c.map((v) => v.toString(16).padStart(2, '0')).join('')
}

export function parseHex(text: string): Rgb | null {
  const m = /^#?([0-9a-f]{6})$/i.exec(text.trim())
  if (!m) return null
  const v = parseInt(m[1]!, 16)
  return [(v >> 16) & 255, (v >> 8) & 255, v & 255]
}

export function rgbToHsv([r, g, b]: Rgb): [number, number, number] {
  const rf = r / 255
  const gf = g / 255
  const bf = b / 255
  const max = Math.max(rf, gf, bf)
  const min = Math.min(rf, gf, bf)
  const d = max - min
  let h = 0
  if (d > 0) {
    if (max === rf) h = ((gf - bf) / d) % 6
    else if (max === gf) h = (bf - rf) / d + 2
    else h = (rf - gf) / d + 4
    h *= 60
    if (h < 0) h += 360
  }
  return [h, max === 0 ? 0 : d / max, max]
}

export function hsvToRgb(hue: number, s: number, v: number): Rgb {
  const h = ((hue % 360) + 360) % 360
  const c = v * s
  const x = c * (1 - Math.abs(((h / 60) % 2) - 1))
  const m = v - c
  const [r, g, b] = h < 60 ? [c, x, 0] : h < 120 ? [x, c, 0] : h < 180 ? [0, c, x] : h < 240 ? [0, x, c] : h < 300 ? [x, 0, c] : [c, 0, x]
  return [Math.round((r + m) * 255), Math.round((g + m) * 255), Math.round((b + m) * 255)]
}

const D50 = [0.96422, 1, 0.82521] as const

function linear(v: number): number {
  const c = v / 255
  return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4
}

function gamma(v: number): number {
  const c = v <= 0.0031308 ? v * 12.92 : 1.055 * v ** (1 / 2.4) - 0.055
  return Math.round(Math.min(1, Math.max(0, c)) * 255)
}

function labF(t: number): number {
  return t > 216 / 24389 ? Math.cbrt(t) : ((24389 / 27) * t + 16) / 116
}

function labInv(f: number): number {
  return f ** 3 > 216 / 24389 ? f ** 3 : (116 * f - 16) / (24389 / 27)
}

export function rgbToLab([r, g, b]: Rgb): [number, number, number] {
  const lr = linear(r)
  const lg = linear(g)
  const lb = linear(b)
  const x = 0.4360747 * lr + 0.3850649 * lg + 0.1430804 * lb
  const y = 0.2225045 * lr + 0.7168786 * lg + 0.0606169 * lb
  const z = 0.0139322 * lr + 0.0971045 * lg + 0.7141733 * lb
  const fx = labF(x / D50[0])
  const fy = labF(y / D50[1])
  const fz = labF(z / D50[2])
  return [116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)]
}

export function labToRgbExact(l: number, a: number, b: number): [number, number, number] {
  const fy = (l + 16) / 116
  const x = labInv(fy + a / 500) * D50[0]
  const y = (l > 8 ? fy ** 3 : l / (24389 / 27)) * D50[1]
  const z = labInv(fy - b / 200) * D50[2]
  return [3.1338561 * x - 1.6168667 * y - 0.4906146 * z, -0.9787684 * x + 1.9161415 * y + 0.033454 * z, 0.0719453 * x - 0.2289914 * y + 1.4052427 * z]
}

export function labToRgb(l: number, a: number, b: number): Rgb {
  const [r, g, bl] = labToRgbExact(l, a, b)
  return [gamma(r), gamma(g), gamma(bl)]
}

export function labInGamut(l: number, a: number, b: number): boolean {
  return labToRgbExact(l, a, b).every((c) => c >= -0.001 && c <= 1.001)
}

export function rgbToCmyk([r, g, b]: Rgb): [number, number, number, number] {
  const k = 1 - Math.max(r, g, b) / 255
  if (k >= 1) return [0, 0, 0, 1]
  return [(1 - r / 255 - k) / (1 - k), (1 - g / 255 - k) / (1 - k), (1 - b / 255 - k) / (1 - k), k]
}

export function cmykToRgb(c: number, m: number, y: number, k: number): Rgb {
  return [Math.round(255 * (1 - c) * (1 - k)), Math.round(255 * (1 - m) * (1 - k)), Math.round(255 * (1 - y) * (1 - k))]
}

export function webSafe(c: Rgb): Rgb {
  return [Math.round(c[0] / 51) * 51, Math.round(c[1] / 51) * 51, Math.round(c[2] / 51) * 51]
}

export function nearestPaletteColor(c: readonly [number, number, number], palette: readonly (readonly [number, number, number])[]): [number, number, number] {
  let best = palette[0] ?? c
  let dist = Infinity
  for (const p of palette) {
    const d = 2 * (c[0] - p[0]) ** 2 + 4 * (c[1] - p[1]) ** 2 + 3 * (c[2] - p[2]) ** 2
    if (d < dist) {
      dist = d
      best = p
    }
  }
  return [best[0], best[1], best[2]]
}

export function modeLabel(mode: 'rgb' | 'gray' | 'indexed' | 'duotone' | 'bitmap' | undefined, depth: string | number): string {
  if (mode === 'bitmap') return 'Bitmap'
  return `${mode === 'gray' ? 'Gray' : mode === 'indexed' ? 'Index' : mode === 'duotone' ? 'Duotone' : 'RGB'}/${depth}`
}

export function bitOf(c: readonly [number, number, number]): [number, number, number] {
  const v = grayOf(c)[0] >= 128 ? 255 : 0
  return [v, v, v]
}

export function grayOf(c: readonly [number, number, number]): [number, number, number] {
  const v = Math.floor((30 * c[0] + 59 * c[1] + 11 * c[2] + 50) / 100)
  return [v, v, v]
}

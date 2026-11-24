export interface Pattern {
  readonly id: string
  readonly name: string
  readonly w: number
  readonly h: number
  readonly rgba: Uint8Array
}

function make(id: string, name: string, w: number, h: number, at: (x: number, y: number) => readonly [number, number, number]): Pattern {
  const rgba = new Uint8Array(w * h * 4)
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const [r, g, b] = at(x, y)
      const i = (y * w + x) * 4
      rgba[i] = r
      rgba[i + 1] = g
      rgba[i + 2] = b
      rgba[i + 3] = 255
    }
  }
  return { id, name, w, h, rgba }
}

const GREY: readonly [number, number, number] = [204, 204, 204]
const WHITE: readonly [number, number, number] = [255, 255, 255]
const INK: readonly [number, number, number] = [64, 64, 64]

function hash(x: number, y: number): number {
  let h = Math.imul(x * 374761393 + y * 668265263, 1274126177) >>> 0
  h = Math.imul(h ^ (h >>> 13), 1103515245) >>> 0
  return (h ^ (h >>> 16)) / 4294967296
}

function smoothNoise(x: number, y: number, period: number): number {
  const fx = Math.floor(x)
  const fy = Math.floor(y)
  const ax = x - fx
  const ay = y - fy
  const n = (i: number, j: number) => hash(((fx + i) % period + period) % period, ((fy + j) % period + period) % period)
  const sx = ax * ax * (3 - 2 * ax)
  const sy = ay * ay * (3 - 2 * ay)
  const top = n(0, 0) + (n(1, 0) - n(0, 0)) * sx
  const bottom = n(0, 1) + (n(1, 1) - n(0, 1)) * sx
  return top + (bottom - top) * sy
}

function grey(v: number): readonly [number, number, number] {
  const g = Math.round(Math.min(255, Math.max(0, v)))
  return [g, g, g]
}

export const BUILT_IN_PATTERNS: readonly Pattern[] = [
  make('checker', 'Checkerboard', 16, 16, (x, y) => ((x >> 3) + (y >> 3)) % 2 === 0 ? WHITE : GREY),
  make('diagonal', 'Diagonal Lines', 12, 12, (x, y) => ((x + y) % 12 < 3 ? INK : WHITE)),
  make('dots', 'Dots', 12, 12, (x, y) => (Math.hypot(x - 5.5, y - 5.5) < 3 ? INK : WHITE)),
  make('bricks', 'Bricks', 32, 16, (x, y) => {
    const row = y < 8 ? 0 : 1
    const bx = (x + row * 16) % 32
    return y % 8 === 7 || bx === 31 || bx === 15 ? [150, 150, 150] : [184, 92, 64]
  }),
  make('noise', 'Noise', 64, 64, (x, y) => grey(255 * (0.55 * smoothNoise(x / 8, y / 8, 8) + 0.3 * smoothNoise(x / 4, y / 4, 16) + 0.15 * hash(x, y)))),
  make('weave', 'Canvas Weave', 32, 32, (x, y) => {
    const warp = Math.sin(((x % 8) / 8) * Math.PI) * (((y >> 2) & 1) === 0 ? 1 : 0.55)
    const weft = Math.sin(((y % 8) / 8) * Math.PI) * (((x >> 2) & 1) === 0 ? 0.55 : 1)
    return grey(70 + 170 * Math.max(warp, weft) + 15 * (hash(x, y) - 0.5))
  }),
]

export function patternThumb(p: Pattern, size: number): Uint8ClampedArray {
  const out = new Uint8ClampedArray(size * size * 4)
  const step = Math.max(1, Math.max(p.w, p.h) / size)
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      const sx = Math.floor(x * step) % p.w
      const sy = Math.floor(y * step) % p.h
      const s = (sy * p.w + sx) * 4
      const d = (y * size + x) * 4
      out[d] = p.rgba[s]!
      out[d + 1] = p.rgba[s + 1]!
      out[d + 2] = p.rgba[s + 2]!
      out[d + 3] = 255
    }
  }
  return out
}

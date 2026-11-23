// Patterns (Edit > Define Pattern, Edit > Fill > Pattern): a page-side preset library,
// as Photoshop's patterns are presets rather than document content. Fills send the
// tile's pixels with the op (protocol §5.1, fill.pattern).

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

export const BUILT_IN_PATTERNS: readonly Pattern[] = [
  make('checker', 'Checkerboard', 16, 16, (x, y) => ((x >> 3) + (y >> 3)) % 2 === 0 ? WHITE : GREY),
  make('diagonal', 'Diagonal Lines', 12, 12, (x, y) => ((x + y) % 12 < 3 ? INK : WHITE)),
  make('dots', 'Dots', 12, 12, (x, y) => (Math.hypot(x - 5.5, y - 5.5) < 3 ? INK : WHITE)),
  make('bricks', 'Bricks', 32, 16, (x, y) => {
    const row = y < 8 ? 0 : 1
    const bx = (x + row * 16) % 32
    return y % 8 === 7 || bx === 31 || bx === 15 ? [150, 150, 150] : [184, 92, 64]
  }),
]

// A small preview of a pattern, tiled, as RGBA for an ImageCanvas.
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

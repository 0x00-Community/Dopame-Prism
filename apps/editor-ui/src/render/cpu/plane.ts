export interface ChunkRect {
  readonly x0: number
  readonly y0: number
  readonly x1: number
  readonly y1: number
  readonly cx: number
  readonly cy: number
  readonly cw: number
  readonly ch: number
  readonly dw: number
  readonly dh: number
}

export function chunkLayout(width: number, height: number, step: number, apron: number): ChunkRect[] {
  const out: ChunkRect[] = []
  for (let y0 = 0; y0 < height; y0 += step) {
    for (let x0 = 0; x0 < width; x0 += step) {
      const x1 = Math.min(width, x0 + step)
      const y1 = Math.min(height, y0 + step)
      const cx = Math.max(0, x0 - apron)
      const cy = Math.max(0, y0 - apron)
      const right = Math.min(width, x1 + apron)
      const bottom = Math.min(height, y1 + apron)
      out.push({ x0, y0, x1, y1, cx, cy, cw: right - cx, ch: bottom - cy, dw: right - x0, dh: bottom - y0 })
    }
  }
  return out
}

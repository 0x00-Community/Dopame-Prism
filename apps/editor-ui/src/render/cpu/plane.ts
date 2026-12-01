export interface ChunkRect {
  readonly x0: number
  readonly y0: number
  readonly x1: number
  readonly y1: number
  readonly cw: number
  readonly ch: number
}

export function chunkAt(i: number, j: number, width: number, height: number, step: number, apron: number): ChunkRect {
  const x0 = i * step
  const y0 = j * step
  const x1 = Math.min(width, x0 + step)
  const y1 = Math.min(height, y0 + step)
  return { x0, y0, x1, y1, cw: x1 - x0 + apron, ch: y1 - y0 + apron }
}

export function chunkLayout(width: number, height: number, step: number, apron: number): ChunkRect[] {
  const out: ChunkRect[] = []
  for (let j = 0; j * step < height; j++) {
    for (let i = 0; i * step < width; i++) out.push(chunkAt(i, j, width, height, step, apron))
  }
  return out
}

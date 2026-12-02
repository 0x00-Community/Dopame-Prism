export interface PixelDiffOptions {
  readonly width: number
  readonly height: number
  readonly channels?: number
  readonly strideA?: number
  readonly strideB?: number
  readonly x0?: number
  readonly x1?: number
  readonly scale?: number
  readonly threshold?: number
}

export interface PixelDiff {
  readonly max: number
  readonly maxAt: number
  readonly sum: number
  readonly samples: number
  readonly over: number
  readonly pixels: number
  readonly box: { readonly x: number; readonly y: number; readonly w: number; readonly h: number } | null
}

export function pixelDiff(a: ArrayLike<number>, b: ArrayLike<number>, o: PixelDiffOptions): PixelDiff {
  const channels = o.channels ?? 4
  const sa = o.strideA ?? channels
  const sb = o.strideB ?? channels
  const scale = o.scale ?? 1
  const threshold = o.threshold ?? 1
  const from = o.x0 ?? 0
  const to = o.x1 ?? o.width
  let max = 0
  let maxAt = -1
  let sum = 0
  let samples = 0
  let over = 0
  let pixels = 0
  let bx0 = Infinity
  let by0 = Infinity
  let bx1 = -Infinity
  let by1 = -Infinity
  for (let y = 0; y < o.height; y++) {
    for (let x = from; x < to; x++) {
      const p = y * o.width + x
      let worst = 0
      for (let c = 0; c < channels; c++) {
        const d = Math.abs(a[p * sa + c]! - b[p * sb + c]!) * scale
        sum += d
        samples++
        if (d > threshold) over++
        if (d > max) {
          max = d
          maxAt = p
        }
        if (d > worst) worst = d
      }
      if (worst === 0) continue
      pixels++
      bx0 = Math.min(bx0, x)
      by0 = Math.min(by0, y)
      bx1 = Math.max(bx1, x + 1)
      by1 = Math.max(by1, y + 1)
    }
  }
  return { max, maxAt, sum, samples, over, pixels, box: pixels ? { x: bx0, y: by0, w: bx1 - bx0, h: by1 - by0 } : null }
}

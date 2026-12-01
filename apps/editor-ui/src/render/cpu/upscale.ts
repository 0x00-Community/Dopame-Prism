export function upscale(src: Uint8ClampedArray, w: number, h: number, k: number): Uint8ClampedArray<ArrayBuffer> {
  const out = new Uint8ClampedArray(w * k * h * k * 4)
  const from = new Uint32Array(src.buffer, src.byteOffset, w * h)
  const to = new Uint32Array(out.buffer)
  const stride = w * k
  for (let y = 0; y < h; y++) {
    const row = y * k * stride
    for (let x = 0; x < w; x++) {
      const v = from[y * w + x]!
      const at = row + x * k
      for (let i = 0; i < k; i++) to[at + i] = v
    }
    for (let j = 1; j < k; j++) to.copyWithin(row + j * stride, row, row + stride)
  }
  return out
}

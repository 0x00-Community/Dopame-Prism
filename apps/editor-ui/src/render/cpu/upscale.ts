export function upscale(src: Uint8ClampedArray, w: number, h: number, k: number, x0 = 0, y0 = 0, cw = w - x0, ch = h - y0): Uint8ClampedArray<ArrayBuffer> {
  const out = new Uint8ClampedArray(cw * k * ch * k * 4)
  const from = new Uint32Array(src.buffer, src.byteOffset, w * h)
  const to = new Uint32Array(out.buffer)
  const stride = cw * k
  for (let y = 0; y < ch; y++) {
    const row = y * k * stride
    const at0 = (y0 + y) * w + x0
    for (let x = 0; x < cw; x++) {
      const v = from[at0 + x]!
      const at = row + x * k
      for (let i = 0; i < k; i++) to[at + i] = v
    }
    for (let j = 1; j < k; j++) to.copyWithin(row + j * stride, row, row + stride)
  }
  return out
}

export function extend(src: Uint8ClampedArray, w: number, h: number, cw: number, ch: number, ow: number, oh: number): Uint8ClampedArray<ArrayBuffer> {
  const out = new Uint8ClampedArray(ow * oh * 4)
  const from = new Uint32Array(src.buffer, src.byteOffset, w * h)
  const to = new Uint32Array(out.buffer)
  const lastX = Math.min(w, cw) - 1
  const lastY = Math.min(h, ch) - 1
  if (lastX < 0 || lastY < 0) return out
  for (let y = 0; y < oh; y++) {
    const at0 = Math.min(y, lastY) * w
    const row = y * ow
    const n = Math.min(ow, lastX + 1)
    to.set(from.subarray(at0, at0 + n), row)
    if (ow > n) to.fill(from[at0 + lastX]!, row + n, row + ow)
  }
  return out
}

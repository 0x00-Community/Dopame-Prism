export interface ClipPixels {
  readonly depth: 8 | 16
  readonly bytes: Uint8Array
}

export function maskClipPixels(pixels: ClipPixels, mask: Uint8Array | null, count: number): boolean {
  const { bytes } = pixels
  let any = false
  if (pixels.depth === 8) {
    for (let i = 0; i < count; i++) {
      if (mask) bytes[i * 4 + 3] = Math.round((bytes[i * 4 + 3]! * mask[i]!) / 255)
      any ||= bytes[i * 4 + 3]! > 0
    }
    return any
  }
  const low = count * 4
  for (let i = 0; i < count; i++) {
    const at = i * 4 + 3
    let a = bytes[at]! * 256 + bytes[low + at]!
    if (mask) {
      a = Math.round((a * mask[i]!) / 255)
      bytes[at] = a >> 8
      bytes[low + at] = a & 255
    }
    any ||= a > 0
  }
  return any
}

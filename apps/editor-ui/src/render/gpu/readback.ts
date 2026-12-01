import type { Rect } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'

export interface Probe {
  buffer: GPUBuffer
  frame: number
  filter: boolean
}

export async function mapRead<T>(buffer: GPUBuffer, read: (bytes: Uint8Array) => T): Promise<T> {
  try {
    await buffer.mapAsync(GPUMapMode.READ)
    const value = read(new Uint8Array(buffer.getMappedRange()))
    buffer.unmap()
    return value
  } finally {
    buffer.destroy()
  }
}

export async function readAtlas(device: GPUDevice, atlas: PageAtlas, slot: number | undefined, rect: Rect, width: number, height: number): Promise<Uint8Array> {
  const bpp = atlas.bpp
  const bytesPerRow = Math.ceil((rect.w * bpp) / 256) * 256
  const buffer = device.createBuffer({ size: bytesPerRow * rect.h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
  const encoder = device.createCommandEncoder({ label: 'atlas readback' })
  const absent = slot === undefined ? [rect] : atlas.copyOut(slot, rect, width, height, (src, at, size) =>
    encoder.copyTextureToBuffer(src, { buffer, offset: at.y * bytesPerRow + at.x * bpp, bytesPerRow, rowsPerImage: size.height }, size))
  device.queue.submit([encoder.finish()])
  const out = await mapRead(buffer, (mapped) => {
    const rows = new Uint8Array(rect.w * rect.h * bpp)
    for (let y = 0; y < rect.h; y++) rows.set(mapped.subarray(y * bytesPerRow, y * bytesPerRow + rect.w * bpp), y * rect.w * bpp)
    return rows
  })
  const fill = slot === undefined ? atlas.fill : atlas.fillOf(slot)
  if (fill !== 0) {
    for (const r of absent) {
      for (let y = r.y - rect.y; y < r.y - rect.y + r.h; y++) out.fill(fill, (y * rect.w + (r.x - rect.x)) * bpp, (y * rect.w + (r.x - rect.x) + r.w) * bpp)
    }
  }
  return out
}

export async function readTexture(device: GPUDevice, texture: GPUTexture, rect: Rect, submit: (encoder: GPUCommandEncoder) => void): Promise<Uint8Array> {
  const bytesPerRow = Math.ceil((rect.w * 4) / 256) * 256
  const buffer = device.createBuffer({ size: bytesPerRow * rect.h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
  const encoder = device.createCommandEncoder({ label: 'texture readback' })
  encoder.copyTextureToBuffer({ texture, origin: { x: rect.x, y: rect.y } }, { buffer, bytesPerRow, rowsPerImage: rect.h }, { width: rect.w, height: rect.h })
  submit(encoder)
  return mapRead(buffer, (mapped) => {
    const out = new Uint8Array(rect.w * rect.h * 4)
    for (let y = 0; y < rect.h; y++) out.set(mapped.subarray(y * bytesPerRow, y * bytesPerRow + rect.w * 4), y * rect.w * 4)
    return out
  })
}

export function copyTexture(device: GPUDevice, encoder: GPUCommandEncoder, texture: GPUTexture, rect: Rect, bpp: number): () => Promise<Uint8Array> {
  const bytesPerRow = Math.ceil((rect.w * bpp) / 256) * 256
  const buffer = device.createBuffer({ size: bytesPerRow * rect.h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
  encoder.copyTextureToBuffer({ texture, origin: { x: rect.x, y: rect.y } }, { buffer, bytesPerRow, rowsPerImage: rect.h }, { width: rect.w, height: rect.h })
  return () =>
    mapRead(buffer, (bytes) => {
      const out = new Uint8Array(rect.w * rect.h * bpp)
      for (let y = 0; y < rect.h; y++) out.set(bytes.subarray(y * bytesPerRow, y * bytesPerRow + rect.w * bpp), y * rect.w * bpp)
      return out
    })
}

export function diffStats(a: ArrayLike<number>, b: ArrayLike<number>, rect: Rect, scale: number): { max: number; count: number; box: Rect | null } {
  let max = 0
  let count = 0
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (let p = 0; p < rect.w * rect.h; p++) {
    let d = 0
    for (let c = 0; c < 4; c++) d = Math.max(d, Math.abs(a[p * 4 + c]! - b[p * 4 + c]!) * scale)
    if (d === 0) continue
    count++
    max = Math.max(max, d)
    const x = p % rect.w
    const y = (p - x) / rect.w
    x0 = Math.min(x0, x)
    y0 = Math.min(y0, y)
    x1 = Math.max(x1, x + 1)
    y1 = Math.max(y1, y + 1)
  }
  return { max: Math.round(max * 1000) / 1000, count, box: count ? { x: rect.x + x0, y: rect.y + y0, w: x1 - x0, h: y1 - y0 } : null }
}

export function encodeProbe(
  device: GPUDevice,
  encoder: GPUCommandEncoder,
  composite: GPUTexture,
  region: { level: number; x: number; y: number },
  at: { x: number; y: number },
): GPUBuffer | null {
  const n = 2 ** region.level
  const x = Math.floor(at.x / n) - region.x
  const y = Math.floor(at.y / n) - region.y
  if (x < 0 || y < 0 || x >= composite.width || y >= composite.height) return null
  const buffer = device.createBuffer({ label: 'probe', size: 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
  encoder.copyTextureToBuffer({ texture: composite, origin: { x, y } }, { buffer, bytesPerRow: 256 }, { width: 1, height: 1 })
  return buffer
}

export async function logProbe(probe: Probe): Promise<void> {
  const rgba = await mapRead(probe.buffer, (mapped) => [...mapped.subarray(0, 4)])
  console.log(`[probe] ${JSON.stringify({ frame: probe.frame, t: Math.round(performance.now()), rgba, filter: probe.filter })}`)
}

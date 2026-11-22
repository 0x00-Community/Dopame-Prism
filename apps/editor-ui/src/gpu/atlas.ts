import type { Rect } from '../core/types.ts'

export const TILE = 256
export const SHEET = 2048
export const CELLS = SHEET / TILE
export const PAGES_PER_SHEET = CELLS * CELLS

export interface TileSpan {
  readonly tx: number
  readonly ty: number
  readonly rect: Rect
}

export function tilesOf(rect: Rect, width: number, height: number): TileSpan[] {
  const out: TileSpan[] = []
  const x0 = Math.max(0, rect.x)
  const y0 = Math.max(0, rect.y)
  const x1 = Math.min(width, rect.x + rect.w)
  const y1 = Math.min(height, rect.y + rect.h)
  if (x1 <= x0 || y1 <= y0) return out
  for (let ty = Math.floor(y0 / TILE); ty * TILE < y1; ty++) {
    for (let tx = Math.floor(x0 / TILE); tx * TILE < x1; tx++) {
      const x = Math.max(x0, tx * TILE)
      const y = Math.max(y0, ty * TILE)
      out.push({ tx, ty, rect: { x, y, w: Math.min(x1, (tx + 1) * TILE) - x, h: Math.min(y1, (ty + 1) * TILE) - y } })
    }
  }
  return out
}

export function cellOf(page: number): { x: number; y: number; sheet: number } {
  const cell = page % PAGES_PER_SHEET
  return { x: (cell % CELLS) * TILE, y: Math.floor(cell / CELLS) * TILE, sheet: Math.floor(page / PAGES_PER_SHEET) }
}

export class PageAtlas {
  readonly device: GPUDevice
  readonly format: 'rgba8unorm' | 'r8unorm'
  readonly fill: number
  readonly bpp: number
  readonly tilesX: number
  readonly tilesY: number
  readonly tilesPer: number
  texture: GPUTexture
  table: GPUBuffer
  #usage: number
  #sheets: number
  #slots: number
  #cpu: Uint32Array<ArrayBuffer>
  #dirty = true
  #free: number[] = []
  #next = 0
  #fillBuffer: GPUBuffer

  constructor(device: GPUDevice, width: number, height: number, format: 'rgba8unorm' | 'r8unorm', fill: number, usage: number, slots: number) {
    this.device = device
    this.format = format
    this.fill = fill
    this.bpp = format === 'rgba8unorm' ? 4 : 1
    this.tilesX = Math.ceil(width / TILE)
    this.tilesY = Math.ceil(height / TILE)
    this.tilesPer = this.tilesX * this.tilesY
    this.#usage = usage | GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.TEXTURE_BINDING
    this.#sheets = 1
    this.texture = this.#createTexture(1)
    this.#slots = slots
    this.#cpu = new Uint32Array(Math.max(1, slots * this.tilesPer))
    this.table = this.#createTable(this.#cpu.length)
    const bytes = TILE * TILE * this.bpp
    this.#fillBuffer = device.createBuffer({ label: `${format} page fill`, size: bytes, usage: GPUBufferUsage.COPY_SRC, mappedAtCreation: true })
    new Uint8Array(this.#fillBuffer.getMappedRange()).fill(fill)
    this.#fillBuffer.unmap()
  }

  get pagesInUse(): number {
    return this.#next - this.#free.length
  }

  get bytes(): number {
    return this.#sheets * SHEET * SHEET * this.bpp + this.table.size
  }

  #createTexture(sheets: number): GPUTexture {
    return this.device.createTexture({ label: `${this.format} atlas x${sheets}`, size: { width: SHEET, height: SHEET, depthOrArrayLayers: sheets }, format: this.format, usage: this.#usage })
  }

  #createTable(entries: number): GPUBuffer {
    return this.device.createBuffer({ label: `${this.format} page table`, size: entries * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
  }

  growSlots(slots: number): void {
    if (slots <= this.#slots) return
    const next = new Uint32Array(slots * this.tilesPer)
    next.set(this.#cpu)
    this.#cpu = next
    this.#slots = slots
    this.table.destroy()
    this.table = this.#createTable(next.length)
    this.#dirty = true
  }

  page(slot: number, tx: number, ty: number): number {
    return this.#cpu[slot * this.tilesPer + ty * this.tilesX + tx]!
  }

  #allocate(count: number): number[] {
    const out: number[] = []
    while (out.length < count && this.#free.length) out.push(this.#free.pop()!)
    const fresh = count - out.length
    if (fresh > 0) {
      const needed = Math.ceil((this.#next + fresh) / PAGES_PER_SHEET)
      if (needed > this.#sheets) this.#grow(needed + 1)
      for (let i = 0; i < fresh; i++) out.push(this.#next++)
    }
    return out
  }

  reserve(pages: number): void {
    const needed = Math.ceil((this.pagesInUse + pages) / PAGES_PER_SHEET)
    if (needed > this.#sheets) this.#grow(needed)
  }

  #grow(sheets: number): void {
    const next = this.#createTexture(sheets)
    const encoder = this.device.createCommandEncoder({ label: 'grow atlas' })
    encoder.copyTextureToTexture({ texture: this.texture }, { texture: next }, { width: SHEET, height: SHEET, depthOrArrayLayers: this.#sheets })
    this.device.queue.submit([encoder.finish()])
    this.texture.destroy()
    this.texture = next
    this.#sheets = sheets
  }

  ensure(slot: number, rect: Rect, width: number, height: number): void {
    this.#claim(tilesOf(rect, width, height).map((t) => ({ index: slot * this.tilesPer + t.ty * this.tilesX + t.tx, fill: true })))
  }

  #claim(wanted: ReadonlyArray<{ index: number; fill: boolean }>): void {
    const missing = wanted.filter((w) => this.#cpu[w.index] === 0)
    if (missing.length === 0) return
    const pages = this.#allocate(missing.length)
    let encoder: GPUCommandEncoder | null = null
    missing.forEach((w, i) => {
      const page = pages[i]!
      this.#cpu[w.index] = page + 1
      if (!w.fill) return
      encoder ??= this.device.createCommandEncoder({ label: 'fill pages' })
      const c = cellOf(page)
      encoder.copyBufferToTexture({ buffer: this.#fillBuffer, bytesPerRow: TILE * this.bpp }, { texture: this.texture, origin: { x: c.x, y: c.y, z: c.sheet } }, { width: TILE, height: TILE })
    })
    if (encoder) this.device.queue.submit([(encoder as GPUCommandEncoder).finish()])
    this.#dirty = true
  }

  drop(slot: number, tx: number, ty: number): void {
    const index = slot * this.tilesPer + ty * this.tilesX + tx
    const p = this.#cpu[index]!
    if (p === 0) return
    this.#free.push(p - 1)
    this.#cpu[index] = 0
    this.#dirty = true
  }

  dropSlot(slot: number): void {
    for (let ty = 0; ty < this.tilesY; ty++) for (let tx = 0; tx < this.tilesX; tx++) this.drop(slot, tx, ty)
  }

  write(slot: number, rect: Rect, data: Uint8Array, stride: number, width: number, height: number): void {
    const writes: Array<{ t: TileSpan; offset: number }> = []
    const claims: Array<{ index: number; fill: boolean }> = []
    for (const t of tilesOf(rect, width, height)) {
      const offset = (t.rect.y - rect.y) * stride + (t.rect.x - rect.x) * this.bpp
      const full = t.rect.w === TILE && t.rect.h === TILE
      if (isUniform(data, offset, stride, t.rect.w * this.bpp, t.rect.h, this.fill) && (full || this.page(slot, t.tx, t.ty) === 0)) {
        if (full) this.drop(slot, t.tx, t.ty)
        continue
      }
      claims.push({ index: slot * this.tilesPer + t.ty * this.tilesX + t.tx, fill: !full })
      writes.push({ t, offset })
    }
    this.#claim(claims)
    const queue = this.device.queue
    for (const { t, offset } of writes) {
      const c = cellOf(this.page(slot, t.tx, t.ty) - 1)
      queue.writeTexture(
        { texture: this.texture, origin: { x: c.x + (t.rect.x - t.tx * TILE), y: c.y + (t.rect.y - t.ty * TILE), z: c.sheet } },
        data as Uint8Array<ArrayBuffer>,
        { offset, bytesPerRow: stride, rowsPerImage: t.rect.h },
        { width: t.rect.w, height: t.rect.h },
      )
    }
  }

  copyOut(slot: number, rect: Rect, width: number, height: number, sink: (src: GPUTexelCopyTextureInfo, at: { x: number; y: number }, size: { width: number; height: number }) => void): Rect[] {
    const absent: Rect[] = []
    for (const t of tilesOf(rect, width, height)) {
      const p = this.page(slot, t.tx, t.ty)
      if (p === 0) {
        absent.push(t.rect)
        continue
      }
      const c = cellOf(p - 1)
      sink({ texture: this.texture, origin: { x: c.x + (t.rect.x - t.tx * TILE), y: c.y + (t.rect.y - t.ty * TILE), z: c.sheet } }, { x: t.rect.x - rect.x, y: t.rect.y - rect.y }, { width: t.rect.w, height: t.rect.h })
    }
    return absent
  }

  sync(): void {
    if (!this.#dirty) return
    this.device.queue.writeBuffer(this.table, 0, this.#cpu)
    this.#dirty = false
  }

  destroy(): void {
    this.texture.destroy()
    this.table.destroy()
    this.#fillBuffer.destroy()
  }
}

function isUniform(data: Uint8Array, offset: number, stride: number, rowBytes: number, rows: number, value: number): boolean {
  const aligned = (data.byteOffset + offset) % 4 === 0 && stride % 4 === 0 && rowBytes % 4 === 0
  if (aligned) {
    const words = new Uint32Array(data.buffer, 0, Math.floor((data.byteOffset + data.byteLength) / 4))
    const word = (value * 0x01010101) >>> 0
    const base = (data.byteOffset + offset) / 4
    for (let y = 0; y < rows; y++) {
      const start = base + (y * stride) / 4
      for (let i = start; i < start + rowBytes / 4; i++) if (words[i] !== word) return false
    }
    return true
  }
  for (let y = 0; y < rows; y++) {
    const start = offset + y * stride
    for (let i = start; i < start + rowBytes; i++) if (data[i] !== value) return false
  }
  return true
}

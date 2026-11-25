import type { Rect } from '../../model/types.ts'

export const TILE = 256
export const SHEET = 2048
export const CELLS = SHEET / TILE
export const PAGES_PER_SHEET = CELLS * CELLS
export const LEVELS = 5
export const MISSING = 0xffffffff

export interface TileSpan {
  readonly tx: number
  readonly ty: number
  readonly rect: Rect
}

export interface LevelGeometry {
  readonly width: readonly number[]
  readonly height: readonly number[]
  readonly tilesX: readonly number[]
  readonly tilesY: readonly number[]
  readonly offset: readonly number[]
  readonly stride: number
}

export function levelGeometry(width: number, height: number): LevelGeometry {
  const w: number[] = []
  const h: number[] = []
  const tx: number[] = []
  const ty: number[] = []
  const offset: number[] = []
  let at = 0
  for (let level = 0; level < LEVELS; level++) {
    const n = 2 ** level
    w.push(Math.ceil(width / n))
    h.push(Math.ceil(height / n))
    tx.push(Math.ceil(w[level]! / TILE))
    ty.push(Math.ceil(h[level]! / TILE))
    offset.push(at)
    at += tx[level]! * ty[level]!
  }
  return { width: w, height: h, tilesX: tx, tilesY: ty, offset, stride: at }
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

export function levelRect(rect: Rect, level: number): Rect {
  const n = 2 ** level
  const x = Math.floor(rect.x / n)
  const y = Math.floor(rect.y / n)
  return { x, y, w: Math.ceil((rect.x + rect.w) / n) - x, h: Math.ceil((rect.y + rect.h) / n) - y }
}

class PagePool {
  readonly device: GPUDevice
  readonly format: 'rgba8unorm' | 'r8unorm'
  readonly bpp: number
  readonly fill: number
  readonly budget: number
  texture: GPUTexture
  used = new Uint32Array(0)
  owner = new Int32Array(0)
  #usage: number
  #sheets = 1
  #free: number[] = []
  #next = 0
  #fillBuffers = new Map<number, GPUBuffer>()
  #warned = false

  constructor(device: GPUDevice, format: 'rgba8unorm' | 'r8unorm', fill: number, usage: number, budget: number) {
    this.device = device
    this.format = format
    this.bpp = format === 'rgba8unorm' ? 4 : 1
    this.fill = fill
    this.budget = budget
    this.#usage = usage | GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.TEXTURE_BINDING
    this.texture = this.#create(1)
    this.#resizeMeta(PAGES_PER_SHEET)
  }

  #fillBuffer(value: number): GPUBuffer {
    let buffer = this.#fillBuffers.get(value)
    if (!buffer) {
      const size = TILE * TILE * this.bpp
      buffer = this.device.createBuffer({ label: `${this.format} page fill ${value}`, size, usage: GPUBufferUsage.COPY_SRC, mappedAtCreation: true })
      new Uint8Array(buffer.getMappedRange()).fill(value)
      buffer.unmap()
      this.#fillBuffers.set(value, buffer)
    }
    return buffer
  }

  get inUse(): number {
    return this.#next - this.#free.length
  }

  get bytes(): number {
    return this.#sheets * SHEET * SHEET * this.bpp
  }

  #create(sheets: number): GPUTexture {
    return this.device.createTexture({ label: `${this.format} pages x${sheets}`, size: { width: SHEET, height: SHEET, depthOrArrayLayers: sheets }, format: this.format, usage: this.#usage })
  }

  #resizeMeta(pages: number): void {
    if (this.used.length >= pages) return
    const used = new Uint32Array(pages)
    used.set(this.used)
    const owner = new Int32Array(pages).fill(-1)
    owner.set(this.owner)
    this.used = used
    this.owner = owner
  }

  #grow(sheets: number): void {
    const next = this.#create(sheets)
    const encoder = this.device.createCommandEncoder({ label: 'grow pages' })
    encoder.copyTextureToTexture({ texture: this.texture }, { texture: next }, { width: SHEET, height: SHEET, depthOrArrayLayers: this.#sheets })
    this.device.queue.submit([encoder.finish()])
    this.texture.destroy()
    this.texture = next
    this.#sheets = sheets
    this.#resizeMeta(sheets * PAGES_PER_SHEET)
  }

  reserve(pages: number): void {
    const needed = Math.ceil(Math.min(this.budget, this.inUse + pages) / PAGES_PER_SHEET)
    if (needed > this.#sheets) this.#grow(needed)
  }

  allocate(count: number, evict: (needed: number) => void): number[] {
    if (this.#free.length < count && this.#next + (count - this.#free.length) > this.budget) evict(count - this.#free.length - Math.max(0, this.budget - this.#next))
    const out: number[] = []
    while (out.length < count && this.#free.length) out.push(this.#free.pop()!)
    const fresh = count - out.length
    if (fresh > 0) {
      if (this.#next + fresh > this.budget && !this.#warned) {
        this.#warned = true
        console.log(`[gpu] ${this.format} pages exceed the budget of ${this.budget}: everything left is pinned or in view`)
      }
      const needed = Math.ceil((this.#next + fresh) / PAGES_PER_SHEET)
      if (needed > this.#sheets) this.#grow(Math.max(needed, Math.min(needed + 1, Math.ceil(this.budget / PAGES_PER_SHEET))))
      for (let i = 0; i < fresh; i++) out.push(this.#next++)
    }
    return out
  }

  release(page: number): void {
    this.owner[page] = -1
    this.#free.push(page)
  }

  fillPages(pages: readonly number[], value = this.fill): void {
    if (pages.length === 0) return
    const encoder = this.device.createCommandEncoder({ label: 'fill pages' })
    const buffer = this.#fillBuffer(value)
    for (const page of pages) {
      const c = cellOf(page)
      const origin = { x: c.x, y: c.y, z: c.sheet }
      encoder.copyBufferToTexture({ buffer, bytesPerRow: TILE * this.bpp }, { texture: this.texture, origin }, { width: TILE, height: TILE })
    }
    this.device.queue.submit([encoder.finish()])
  }

  destroy(): void {
    this.texture.destroy()
    for (const buffer of this.#fillBuffers.values()) buffer.destroy()
  }
}

export class PageAtlas {
  readonly device: GPUDevice
  readonly fill: number
  readonly geometry: LevelGeometry
  readonly pools: readonly [PagePool, PagePool]
  readonly #width: number
  readonly #height: number
  readonly #srcBpp: number
  table: GPUBuffer
  frame = 1
  #slots: number
  #cpu: Uint32Array<ArrayBuffer>
  #dirty = true
  readonly #pinned = new Set<number>()

  constructor(device: GPUDevice, width: number, height: number, format: 'rgba8unorm' | 'r8unorm', fill: number, usage: number, slots: number, budgets: readonly [number, number]) {
    this.device = device
    this.fill = fill
    this.#width = width
    this.#height = height
    this.#srcBpp = format === 'rgba8unorm' ? 4 : 1
    this.geometry = levelGeometry(width, height)
    this.pools = [
      new PagePool(device, format, fill, usage, budgets[0]),
      new PagePool(device, 'rgba8unorm', fill, GPUTextureUsage.STORAGE_BINDING, budgets[1]),
    ]
    this.#slots = slots
    this.#cpu = new Uint32Array(Math.max(1, slots * this.geometry.stride))
    this.table = this.#createTable(this.#cpu.length)
  }

  get bpp(): number {
    return this.#srcBpp
  }

  get pagesInUse(): number {
    return this.pools[0].inUse
  }

  get levelPagesInUse(): number {
    return this.pools[1].inUse
  }

  get bytes(): number {
    return this.pools[0].bytes + this.pools[1].bytes + this.table.size
  }

  get texture(): GPUTexture {
    return this.pools[0].texture
  }

  get levelTexture(): GPUTexture {
    return this.pools[1].texture
  }

  #createTable(entries: number): GPUBuffer {
    return this.device.createBuffer({ label: 'page table', size: entries * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
  }

  #pool(level: number): PagePool {
    return this.pools[level === 0 ? 0 : 1]
  }

  #dims(level: number): [number, number] {
    return [this.geometry.width[level]!, this.geometry.height[level]!]
  }

  index(slot: number, level: number, tx: number, ty: number): number {
    return slot * this.geometry.stride + this.geometry.offset[level]! + ty * this.geometry.tilesX[level]! + tx
  }

  growSlots(slots: number): void {
    if (slots <= this.#slots) return
    const next = new Uint32Array(slots * this.geometry.stride)
    next.set(this.#cpu)
    this.#cpu = next
    this.#slots = slots
    this.table.destroy()
    this.table = this.#createTable(next.length)
    this.#dirty = true
  }

  entry(slot: number, level: number, tx: number, ty: number): number {
    return this.#cpu[this.index(slot, level, tx, ty)]!
  }

  page(slot: number, tx: number, ty: number, level = 0): number {
    const e = this.entry(slot, level, tx, ty)
    return e === 0 || e === MISSING ? 0 : e
  }

  #evict(level: number, needed: number): void {
    const pool = this.#pool(level)
    const candidates: number[] = []
    for (let page = 0; page < pool.owner.length; page++) {
      const owner = pool.owner[page]!
      if (owner < 0 || pool.used[page]! >= this.frame || this.#pinned.has(owner)) continue
      candidates.push(page)
    }
    candidates.sort((a, b) => pool.used[a]! - pool.used[b]!)
    for (const page of candidates.slice(0, needed)) {
      this.#cpu[pool.owner[page]!] = MISSING
      pool.release(page)
    }
    if (candidates.length) this.#dirty = true
  }

  trim(): void {
    for (const level of [0, 1]) {
      const pool = this.pools[level]!
      if (pool.inUse > pool.budget) this.#evict(level, pool.inUse - pool.budget)
    }
  }

  #claim(level: number, indices: readonly number[], fill: readonly boolean[], value = this.fill): void {
    if (indices.length === 0) return
    const pool = this.#pool(level)
    const pages = pool.allocate(indices.length, (needed) => this.#evict(level, needed))
    const toFill: number[] = []
    indices.forEach((index, i) => {
      const page = pages[i]!
      this.#cpu[index] = page + 1
      pool.owner[page] = index
      pool.used[page] = this.frame
      if (fill[i]) toFill.push(page)
    })
    pool.fillPages(toFill, value)
    this.#dirty = true
  }

  ensure(slot: number, rect: Rect, width = this.#width, height = this.#height, level = 0): TileSpan[] {
    const missing: TileSpan[] = []
    const claim: number[] = []
    for (const t of tilesOf(rect, width, height)) {
      const index = this.index(slot, level, t.tx, t.ty)
      const e = this.#cpu[index]!
      if (e === MISSING) missing.push(t)
      else if (e === 0) claim.push(index)
      else this.#pool(level).used[e - 1] = this.frame
    }
    this.#claim(level, claim, claim.map(() => true), this.fillOf(slot))
    return missing
  }

  reserve(pages: number, level = 0): void {
    this.#pool(level).reserve(pages)
  }

  touch(slot: number, level: number, rect: Rect): TileSpan[] {
    const [w, h] = this.#dims(level)
    const missing: TileSpan[] = []
    const pool = this.#pool(level)
    for (const t of tilesOf(rect, w, h)) {
      const e = this.entry(slot, level, t.tx, t.ty)
      if (e === MISSING) missing.push(t)
      else if (e !== 0) pool.used[e - 1] = this.frame
    }
    return missing
  }

  markMissing(slot: number, rect: Rect, bounds: Rect | null, level?: number): void {
    for (let l = 0; l < LEVELS; l++) {
      if (level !== undefined && l !== level) continue
      const [w, h] = this.#dims(l)
      const inside = bounds ? levelRect(bounds, l) : null
      for (const t of tilesOf(levelRect(rect, l), w, h)) {
        const index = this.index(slot, l, t.tx, t.ty)
        const e = this.#cpu[index]!
        if (e !== 0 && e !== MISSING) this.#pool(l).release(e - 1)
        const covered = inside && t.rect.x < inside.x + inside.w && t.rect.y < inside.y + inside.h && t.rect.x + t.rect.w > inside.x && t.rect.y + t.rect.h > inside.y
        this.#cpu[index] = covered ? MISSING : 0
      }
    }
    this.#dirty = true
  }

  pin(slot: number, rect: Rect): void {
    for (const t of tilesOf(rect, this.#width, this.#height)) this.#pinned.add(this.index(slot, 0, t.tx, t.ty))
  }

  unpin(slot: number): void {
    const lo = slot * this.geometry.stride
    const hi = lo + this.geometry.stride
    for (const index of [...this.#pinned]) if (index >= lo && index < hi) this.#pinned.delete(index)
  }

  drop(slot: number, tx: number, ty: number, level = 0): void {
    const index = this.index(slot, level, tx, ty)
    const e = this.#cpu[index]!
    if (e !== 0 && e !== MISSING) this.#pool(level).release(e - 1)
    if (e !== 0) {
      this.#cpu[index] = 0
      this.#dirty = true
    }
  }

  dropSlot(slot: number): void {
    for (let l = 0; l < LEVELS; l++) {
      for (let ty = 0; ty < this.geometry.tilesY[l]!; ty++) for (let tx = 0; tx < this.geometry.tilesX[l]!; tx++) this.drop(slot, tx, ty, l)
    }
    this.unpin(slot)
  }

  readonly #slotFill = new Map<number, number>()

  fillOf(slot: number): number {
    return this.#slotFill.get(slot) ?? this.fill
  }

  setSlotFill(slot: number, value: number): boolean {
    if (this.fillOf(slot) === value) return false
    this.#slotFill.set(slot, value)
    return true
  }

  write(slot: number, rect: Rect, data: Uint8Array, stride: number, width = this.#width, height = this.#height, level = 0): void {
    const pool = this.#pool(level)
    const fill = this.fillOf(slot)
    const writes: Array<{ t: TileSpan; offset: number }> = []
    const claims: number[] = []
    const fills: boolean[] = []
    for (const t of tilesOf(rect, width, height)) {
      const offset = (t.rect.y - rect.y) * stride + (t.rect.x - rect.x) * this.#srcBpp
      const full = t.rect.w === TILE && t.rect.h === TILE
      const index = this.index(slot, level, t.tx, t.ty)
      const e = this.#cpu[index]!
      if (isUniform(data, offset, stride, t.rect.w * this.#srcBpp, t.rect.h, fill) && (full || e === 0)) {
        if (full) this.drop(slot, t.tx, t.ty, level)
        continue
      }
      if (e === 0 || e === MISSING) {
        claims.push(index)
        fills.push(!full)
      } else pool.used[e - 1] = this.frame
      writes.push({ t, offset })
    }
    this.#claim(level, claims, fills, fill)
    const queue = this.device.queue
    for (const { t, offset } of writes) {
      const c = cellOf(this.page(slot, t.tx, t.ty, level) - 1)
      const origin = { x: c.x + (t.rect.x - t.tx * TILE), y: c.y + (t.rect.y - t.ty * TILE), z: c.sheet }
      if (pool.bpp === this.#srcBpp) {
        queue.writeTexture({ texture: pool.texture, origin }, data as Uint8Array<ArrayBuffer>, { offset, bytesPerRow: stride, rowsPerImage: t.rect.h }, { width: t.rect.w, height: t.rect.h })
      } else {
        const wide = new Uint8Array(t.rect.w * t.rect.h * 4)
        for (let y = 0; y < t.rect.h; y++) {
          for (let x = 0; x < t.rect.w; x++) {
            const v = data[offset + y * stride + x]!
            const o = (y * t.rect.w + x) * 4
            wide[o] = v
            wide[o + 1] = v
            wide[o + 2] = v
            wide[o + 3] = 255
          }
        }
        queue.writeTexture({ texture: pool.texture, origin }, wide, { bytesPerRow: t.rect.w * 4, rowsPerImage: t.rect.h }, { width: t.rect.w, height: t.rect.h })
      }
    }
  }

  claimLevel(slot: number, level: number, rect: Rect): TileSpan[] {
    const [w, h] = this.#dims(level)
    const claim: number[] = []
    const ready: TileSpan[] = []
    const n = 2 ** level
    const [w0, h0] = this.#dims(0)
    const tiles0x = Math.ceil(w0 / TILE)
    const tiles0y = Math.ceil(h0 / TILE)
    for (const t of tilesOf(rect, w, h)) {
      const index = this.index(slot, level, t.tx, t.ty)
      const e = this.#cpu[index]!
      if (e === MISSING) continue
      let stored = false
      let missing = false
      for (let sy = t.ty * n; sy < Math.min(tiles0y, (t.ty + 1) * n) && !stored; sy++) {
        for (let sx = t.tx * n; sx < Math.min(tiles0x, (t.tx + 1) * n); sx++) {
          const s = this.#cpu[this.index(slot, 0, sx, sy)]!
          if (s === MISSING) missing = true
          else if (s !== 0) {
            stored = true
            break
          }
        }
      }
      if (!stored) {
        if (!missing) this.drop(slot, t.tx, t.ty, level)
        continue
      }
      if (e === 0) claim.push(index)
      ready.push(t)
    }
    this.#claim(level, claim, claim.map(() => true), this.fillOf(slot))
    return ready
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
      sink({ texture: this.pools[0].texture, origin: { x: c.x + (t.rect.x - t.tx * TILE), y: c.y + (t.rect.y - t.ty * TILE), z: c.sheet } }, { x: t.rect.x - rect.x, y: t.rect.y - rect.y }, { width: t.rect.w, height: t.rect.h })
    }
    return absent
  }

  sync(): void {
    if (!this.#dirty) return
    this.device.queue.writeBuffer(this.table, 0, this.#cpu)
    this.#dirty = false
  }

  destroy(): void {
    this.pools[0].destroy()
    this.pools[1].destroy()
    this.table.destroy()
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

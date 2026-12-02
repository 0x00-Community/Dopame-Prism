import { TILE } from '../../model/display.ts'
import { cellOf, PAGES_PER_SHEET, SHEET } from './atlasGeometry.ts'

const SHARED_OWNER = -2

export type Grant = (bytes: number) => boolean

export class PagePool {
  readonly device: GPUDevice
  readonly format: 'rgba8unorm' | 'r8unorm'
  readonly bpp: number
  readonly fill: number
  readonly #grant: Grant
  readonly #maxSheets: number
  texture: GPUTexture
  used = new Uint32Array(0)
  owner = new Int32Array(0)
  #usage: number
  #sheets = 0
  #free: number[] = []
  #next = 0
  #fillBuffers = new Map<string, GPUBuffer>()
  #warned = false
  readonly #shared = new Map<number, number>()
  readonly #sharedKey = new Map<number, number>()
  readonly #refs = new Map<number, number>()

  constructor(device: GPUDevice, format: 'rgba8unorm' | 'r8unorm', fill: number, usage: number, grant: Grant) {
    this.device = device
    this.format = format
    this.bpp = format === 'rgba8unorm' ? 4 : 1
    this.fill = fill
    this.#grant = grant
    this.#maxSheets = device.limits.maxTextureArrayLayers
    this.#usage = usage | GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.TEXTURE_BINDING
    this.texture = this.#create(0)
  }

  #fillName(value: number, wide: boolean): string {
    return `${wide ? 'w' : 'b'}${value}`
  }

  #fillBuffer(value: number, wide: boolean): GPUBuffer {
    const name = this.#fillName(value, wide)
    let buffer = this.#fillBuffers.get(name)
    if (!buffer) {
      const size = TILE * TILE * this.bpp
      buffer = this.device.createBuffer({ label: `${this.format} page fill ${name}`, size, usage: GPUBufferUsage.COPY_SRC, mappedAtCreation: true })
      if (wide) new Uint32Array(buffer.getMappedRange()).fill(value)
      else new Uint8Array(buffer.getMappedRange()).fill(value)
      buffer.unmap()
      this.#fillBuffers.set(name, buffer)
    }
    return buffer
  }

  get inUse(): number {
    return this.#next - this.#free.length
  }

  get sharedPages(): number {
    return this.#shared.size
  }

  get sharedRefs(): number {
    let n = 0
    for (const refs of this.#refs.values()) n += refs
    return n
  }

  sharedKey(page: number): number | undefined {
    return this.#sharedKey.get(page)
  }

  share(key: number, evict: (needed: number) => void): number {
    let page = this.#shared.get(key)
    if (page === undefined) {
      page = this.allocate(1, evict)[0]!
      this.owner[page] = SHARED_OWNER
      this.#shared.set(key, page)
      this.#sharedKey.set(page, key)
      this.#refs.set(page, 0)
      this.fillKey([page], key)
    }
    this.#refs.set(page, this.#refs.get(page)! + 1)
    return page
  }

  unref(page: number): boolean {
    const refs = this.#refs.get(page)
    if (refs === undefined) return false
    if (refs > 1) {
      this.#refs.set(page, refs - 1)
      return true
    }
    const key = this.#sharedKey.get(page)!
    this.#refs.delete(page)
    this.#sharedKey.delete(page)
    this.#shared.delete(key)
    const wide = this.bpp === 4
    const name = this.#fillName(key, wide)
    if (wide) {
      this.#fillBuffers.get(name)?.destroy()
      this.#fillBuffers.delete(name)
    }
    this.release(page)
    return true
  }

  fillKey(pages: readonly number[], key: number): void {
    this.#fillWith(pages, this.#fillBuffer(key, this.bpp === 4))
  }

  get sheetBytes(): number {
    return SHEET * SHEET * this.bpp
  }

  get sheets(): number {
    return this.#sheets
  }

  get bytes(): number {
    return this.#sheets * this.sheetBytes
  }

  #create(sheets: number): GPUTexture {
    const side = sheets > 0 ? SHEET : 1
    return this.device.createTexture({ label: `${this.format} pages x${sheets}`, size: { width: side, height: side, depthOrArrayLayers: Math.max(1, sheets) }, format: this.format, usage: this.#usage })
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
    if (this.#sheets > 0) {
      const encoder = this.device.createCommandEncoder({ label: 'grow pages' })
      encoder.copyTextureToTexture({ texture: this.texture }, { texture: next }, { width: SHEET, height: SHEET, depthOrArrayLayers: this.#sheets })
      this.device.queue.submit([encoder.finish()])
    }
    this.texture.destroy()
    this.texture = next
    this.#sheets = sheets
    this.#resizeMeta(sheets * PAGES_PER_SHEET)
  }

  #growFor(fresh: number): boolean {
    const needed = Math.ceil((this.#next + fresh) / PAGES_PER_SHEET)
    if (needed <= this.#sheets) return true
    const ahead = Math.min(this.#maxSheets, Math.max(needed, this.#sheets + Math.ceil(this.#sheets / 4)))
    if (ahead > needed && this.#grant((ahead - this.#sheets) * this.sheetBytes)) {
      this.#grow(ahead)
      return true
    }
    if (!this.#grant((needed - this.#sheets) * this.sheetBytes)) return false
    this.#grow(needed)
    return true
  }

  reserve(pages: number): void {
    const fresh = Math.max(0, this.inUse + pages - this.#next)
    if (fresh > 0) this.#growFor(fresh)
  }

  allocate(count: number, evict: (needed: number) => void): number[] {
    const out: number[] = []
    const take = () => {
      while (out.length < count && this.#free.length) out.push(this.#free.pop()!)
    }
    take()
    if (out.length < count && !this.#growFor(count - out.length)) {
      evict(count - out.length - Math.max(0, this.#sheets * PAGES_PER_SHEET - this.#next))
      take()
      const fresh = count - out.length
      const needed = Math.ceil((this.#next + fresh) / PAGES_PER_SHEET)
      if (needed > this.#sheets) {
        if (!this.#warned) {
          this.#warned = true
          console.log(`[gpu] ${this.format} pages exceed the GPU budget: everything left is pinned or in view`)
        }
        this.#grow(needed)
      }
    }
    while (out.length < count) out.push(this.#next++)
    return out
  }

  compact(): Map<number, number> {
    const moves = new Map<number, number>()
    const target = Math.ceil(this.inUse / PAGES_PER_SHEET)
    if (target >= this.#sheets) return moves
    const limit = target * PAGES_PER_SHEET
    const holes: number[] = []
    for (let page = limit - 1; page >= 0; page--) if (page >= this.#next || this.owner[page] === -1) holes.push(page)
    for (let page = limit; page < this.#next; page++) if (this.owner[page] !== -1) moves.set(page, holes.pop()!)
    const next = this.#create(target)
    const encoder = this.device.createCommandEncoder({ label: 'compact pages' })
    if (target > 0) encoder.copyTextureToTexture({ texture: this.texture }, { texture: next }, { width: SHEET, height: SHEET, depthOrArrayLayers: target })
    for (const [from, to] of moves) {
      const a = cellOf(from)
      const b = cellOf(to)
      encoder.copyTextureToTexture({ texture: this.texture, origin: { x: a.x, y: a.y, z: a.sheet } }, { texture: next, origin: { x: b.x, y: b.y, z: b.sheet } }, { width: TILE, height: TILE })
      this.owner[to] = this.owner[from]!
      this.used[to] = this.used[from]!
      this.owner[from] = -1
      const key = this.#sharedKey.get(from)
      if (key !== undefined) {
        this.#sharedKey.delete(from)
        this.#sharedKey.set(to, key)
        this.#shared.set(key, to)
        this.#refs.set(to, this.#refs.get(from)!)
        this.#refs.delete(from)
      }
    }
    this.device.queue.submit([encoder.finish()])
    this.texture.destroy()
    this.texture = next
    this.#sheets = target
    let high = 0
    for (let page = 0; page < limit; page++) if (this.owner[page] !== -1) high = page + 1
    this.#next = high
    this.#free = []
    for (let page = high - 1; page >= 0; page--) if (this.owner[page] === -1) this.#free.push(page)
    return moves
  }

  release(page: number): void {
    this.owner[page] = -1
    this.#free.push(page)
  }

  fillPages(pages: readonly number[], value = this.fill): void {
    this.#fillWith(pages, this.#fillBuffer(value, false))
  }

  #fillWith(pages: readonly number[], buffer: GPUBuffer): void {
    if (pages.length === 0) return
    const encoder = this.device.createCommandEncoder({ label: 'fill pages' })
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

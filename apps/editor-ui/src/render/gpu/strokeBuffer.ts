import type { Rect } from '../../model/types.ts'
import { tilesOf } from './atlasGeometry.ts'

const STROKE_PAGE_BYTES = 256 * 256 * 4
const STROKE_PAGES_INITIAL = 16

export interface Smudge {
  accum: GPUBuffer
  d: number
  started: boolean
  wait: Promise<void> | null
}

export class StrokeBuffer {
  readonly #device: GPUDevice
  readonly #width: number
  readonly #height: number
  readonly #tilesX: number
  #stroke: GPUBuffer
  readonly #table: GPUBuffer
  readonly #cpu: Uint32Array<ArrayBuffer>
  #pages = 0
  #dirty = false
  #smudge: Smudge | null = null
  #acc: GPUBuffer | null = null
  #dual: GPUBuffer | null = null
  #color: GPUBuffer | null = null

  constructor(device: GPUDevice, width: number, height: number, tilesX: number, tilesY: number) {
    this.#device = device
    this.#width = width
    this.#height = height
    this.#tilesX = tilesX
    this.#stroke = this.#create(STROKE_PAGES_INITIAL)
    this.#cpu = new Uint32Array(tilesX * tilesY)
    this.#table = device.createBuffer({
      label: 'stroke page table',
      size: Math.max(4, this.#cpu.byteLength),
      usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST,
    })
  }

  get buffer(): GPUBuffer {
    return this.#stroke
  }

  get acc(): GPUBuffer | null {
    return this.#acc
  }

  get dual(): GPUBuffer | null {
    return this.#dual
  }

  get color(): GPUBuffer | null {
    return this.#color
  }

  useColors(): void {
    if (this.#color) return
    this.#color = this.#create((this.#stroke.size / STROKE_PAGE_BYTES) * 3)
  }

  useDual(): void {
    if (this.#acc) return
    this.#acc = this.#create(this.#stroke.size / STROKE_PAGE_BYTES)
    this.#dual = this.#create(this.#stroke.size / STROKE_PAGE_BYTES)
  }

  get table(): GPUBuffer {
    return this.#table
  }

  get pages(): number {
    return this.#pages
  }

  get smudge(): Smudge | null {
    return this.#smudge
  }

  #create(pages: number): GPUBuffer {
    return this.#device.createBuffer({
      label: `stroke x${pages}`,
      size: pages * STROKE_PAGE_BYTES,
      usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC,
    })
  }

  ensure(encoder: GPUCommandEncoder, rect: Rect, retire: (buffer: GPUBuffer) => void): void {
    const tilesX = this.#tilesX
    const need = tilesOf(rect, this.#width, this.#height).filter((t) => this.#cpu[t.ty * tilesX + t.tx] === 0)
    if (need.length === 0) return
    const total = this.#pages + need.length
    if (total * STROKE_PAGE_BYTES > this.#stroke.size) {
      const pages = Math.max(total, (this.#stroke.size / STROKE_PAGE_BYTES) * 2)
      const grow = (old: GPUBuffer): GPUBuffer => {
        const next = this.#create(pages)
        encoder.copyBufferToBuffer(old, 0, next, 0, this.#pages * STROKE_PAGE_BYTES)
        retire(old)
        return next
      }
      this.#stroke = grow(this.#stroke)
      if (this.#acc) this.#acc = grow(this.#acc)
      if (this.#dual) this.#dual = grow(this.#dual)
      if (this.#color) {
        const next = this.#create(pages * 3)
        encoder.copyBufferToBuffer(this.#color, 0, next, 0, this.#pages * STROKE_PAGE_BYTES * 3)
        retire(this.#color)
        this.#color = next
      }
    }
    for (const t of need) {
      const page = this.#pages++
      this.#cpu[t.ty * tilesX + t.tx] = page + 1
      encoder.clearBuffer(this.#stroke, page * STROKE_PAGE_BYTES, STROKE_PAGE_BYTES)
      if (this.#acc) encoder.clearBuffer(this.#acc, page * STROKE_PAGE_BYTES, STROKE_PAGE_BYTES)
      if (this.#dual) encoder.clearBuffer(this.#dual, page * STROKE_PAGE_BYTES, STROKE_PAGE_BYTES)
      if (this.#color) encoder.clearBuffer(this.#color, page * STROKE_PAGE_BYTES * 3, STROKE_PAGE_BYTES * 3)
    }
    this.#dirty = true
  }

  reset(): void {
    this.#cpu.fill(0)
    this.#pages = 0
    this.#dirty = true
  }

  sync(): void {
    if (this.#dirty) {
      this.#device.queue.writeBuffer(this.#table, 0, this.#cpu)
      this.#dirty = false
    }
  }

  startSmudge(d: number): void {
    this.dropSmudge()
    const accum = this.#device.createBuffer({ label: 'smudge accum', size: d * d * 16, usage: GPUBufferUsage.STORAGE })
    this.#smudge = { accum, d, started: false, wait: null }
  }

  dropSmudge(): void {
    this.#smudge?.accum.destroy()
    this.#smudge = null
  }

  dispose(): void {
    this.dropSmudge()
    this.#stroke.destroy()
    this.#acc?.destroy()
    this.#dual?.destroy()
    this.#color?.destroy()
    this.#table.destroy()
  }
}

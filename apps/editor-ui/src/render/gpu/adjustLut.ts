import { adjustTable } from '../../model/adjustments.ts'
import type { LayerDisplayMeta, PageKind } from '../../model/display.ts'
import { clipRect, intersect } from '../../model/rect.ts'
import type { Adjustment, Rect } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'
import type { GpuEngine } from './device.ts'
import { adjustUniform } from './uniforms.ts'

const PREVIEW_LUT = 3 * 4096

export interface AdjustHost {
  readonly engine: GpuEngine
  readonly width: number
  readonly height: number
  readonly layers: PageAtlas
  readonly levels: GPUBuffer
  slot(id: string): number | undefined
  selBounds(): Rect | null
  selRect(): [number, number, number, number]
  selection(): GPUTexture
  scratch(rect: Rect, format: 'rgba8unorm' | 'r8unorm'): GPUTexture
  copyRegion(encoder: GPUCommandEncoder, atlas: PageAtlas, slot: number, rect: Rect, dst: GPUTexture): void
  downsample(encoder: GPUCommandEncoder, kind: PageKind, slot: number, rect: Rect): void
  markLayer(rect: Rect, id: string): void
  submit(encoder: GPUCommandEncoder): void
  retire(buffer: GPUBuffer): void
}

export class AdjustLut {
  readonly #host: AdjustHost
  #lut: GPUBuffer
  readonly #bases = new Map<string, number>()

  constructor(host: AdjustHost) {
    this.#host = host
    this.#lut = host.engine.device.createBuffer({ label: 'adjust lut', size: PREVIEW_LUT * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC })
  }

  get buffer(): GPUBuffer {
    return this.#lut
  }

  base(id: string): number | undefined {
    return this.#bases.get(id)
  }

  writeLayers(order: readonly LayerDisplayMeta[]): void {
    const device = this.#host.engine.device
    const tables: Array<{ id: string; table: readonly number[] }> = []
    for (const m of order) {
      const table = m.op === 'adjust' && m.adjust ? adjustTable(m.adjust) : null
      if (table) tables.push({ id: m.id, table })
      if (m.gradient?.table) tables.push({ id: `${m.id}#gradient`, table: m.gradient.table })
    }
    this.#bases.clear()
    if (tables.length === 0) return
    const bytes = (PREVIEW_LUT + tables.reduce((n, t) => n + t.table.length, 0)) * 4
    if (this.#lut.size < bytes) {
      const old = this.#lut
      this.#lut = device.createBuffer({ label: 'adjust lut', size: bytes * 2, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC })
      const encoder = device.createCommandEncoder({ label: 'lut grow' })
      encoder.copyBufferToBuffer(old, 0, this.#lut, 0, PREVIEW_LUT * 4)
      this.#host.submit(encoder)
      this.#host.retire(old)
    }
    let base = PREVIEW_LUT
    for (const { id, table } of tables) {
      this.#bases.set(id, base)
      device.queue.writeBuffer(this.#lut, base * 4, new Float32Array(table))
      base += table.length
    }
  }

  writePreview(adj: Adjustment | null): void {
    const table = adj ? adjustTable(adj) : null
    if (table) this.#host.engine.device.queue.writeBuffer(this.#lut, 0, new Float32Array(table))
  }

  bake(id: string, rect: Rect, adj: Adjustment): void {
    const host = this.#host
    const layers = host.layers
    const slot = host.slot(id)
    const selBounds = host.selBounds()
    let r = clipRect(rect, host.width, host.height)
    if (r && selBounds) r = clipRect(intersect(r, selBounds), host.width, host.height)
    if (slot === undefined || !r) return
    const device = host.engine.device
    this.writePreview(adj)
    layers.unshare(slot, r)
    layers.assertPrivate(slot, r)
    layers.sync()
    const scratch = host.scratch(r, 'rgba8unorm')
    const encoder = device.createCommandEncoder({ label: 'adjust' })
    host.copyRegion(encoder, layers, slot, r, scratch)
    const u = adjustUniform(adj)
    const data = new ArrayBuffer(96)
    const ui = new Uint32Array(data)
    const f = new Float32Array(data)
    const i32 = new Int32Array(data)
    ui.set([r.x, r.y, r.w, r.h, u.code, selBounds ? 1 : 0, slot, 0, host.width, host.height, 0, 0], 0)
    f.set(u.a, 12)
    f.set(u.b, 16)
    i32.set(host.selRect(), 20)
    const uniform = device.createBuffer({ label: 'adjust', size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(uniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'adjust' })
    pass.setPipeline(host.engine.adjustPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: host.engine.adjustPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: scratch.createView() },
          { binding: 1, resource: layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 2, resource: { buffer: uniform } },
          { binding: 3, resource: host.selection().createView() },
          { binding: 4, resource: { buffer: layers.table } },
          { binding: 5, resource: { buffer: host.levels } },
          { binding: 7, resource: { buffer: this.#lut } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(r.w / 8), Math.ceil(r.h / 8))
    pass.end()
    host.downsample(encoder, 'pixels', slot, r)
    host.submit(encoder)
    uniform.destroy()
    scratch.destroy()
    host.markLayer(r, id)
  }

  destroy(): void {
    this.#lut.destroy()
  }
}

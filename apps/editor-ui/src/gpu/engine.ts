import { perf } from '../core/perf.ts'
import type { Rect } from '../core/types.ts'
import { ADJUST, BAKE, COMPOSITE, DISPLAY, MASK_BAKE, STAMP } from './shaders.ts'

export interface GpuInfo {
  readonly adapter: string
  readonly features: readonly string[]
  readonly maxTexture: number
  readonly maxStorageBinding: number
  readonly maxBuffer: number
}

export interface LayerGpuMeta {
  readonly id: string
  readonly visible: boolean
  readonly opacity: number
  readonly mode: number
  readonly mask: 0 | 1 | 2
}

export interface FloatMove {
  readonly dx: number
  readonly dy: number
  readonly fill: readonly [number, number, number, number] | null
}

export function grayOf(c: readonly [number, number, number]): number {
  return Math.fround((299 * c[0] + 587 * c[1] + 114 * c[2]) / 255000)
}

export interface StrokeStyle {
  readonly tool: 'brush' | 'eraser'
  readonly color: readonly [number, number, number]
  readonly size: number
  readonly hardness: number
  readonly opacity: number
  readonly flow: number
  readonly clip: Rect | null
  readonly target?: 'pixels' | 'mask'
}

export type AdjustKind = 'invert' | 'desaturate' | 'threshold' | 'levels' | 'hue_saturation' | 'curves' | 'brightness_contrast' | 'posterize'

export interface Adjustment {
  readonly kind: AdjustKind
  readonly params: Readonly<Record<string, number>>
  readonly lut?: readonly number[]
}

const ADJUST_CODES: Record<AdjustKind, number> = { invert: 1, desaturate: 2, threshold: 3, levels: 4, hue_saturation: 5, curves: 6, brightness_contrast: 7, posterize: 8 }

function adjustUniform(adj: Adjustment): { code: number; a: number[]; b: number[] } {
  const p = adj.params
  if (adj.kind === 'threshold') return { code: 3, a: [p.level ?? 128, 0, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'levels') {
    return { code: 4, a: [(p.in_black ?? 0) / 255, (p.in_white ?? 255) / 255, p.gamma ?? 1, (p.out_black ?? 0) / 255], b: [(p.out_white ?? 255) / 255, 0, 0, 0] }
  }
  if (adj.kind === 'brightness_contrast') {
    const contrast = p.contrast ?? 0
    const k = contrast >= 0 ? 1 / (1 - contrast / 101) : 1 + contrast / 100
    return { code: 7, a: [(p.brightness ?? 0) / 255, k, 0, 0], b: [0, 0, 0, 0] }
  }
  if (adj.kind === 'posterize') return { code: 8, a: [p.levels ?? 4, 0, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'hue_saturation') return { code: 5, a: [p.hue ?? 0, (p.saturation ?? 0) / 100, (p.lightness ?? 0) / 100, 0], b: [0, 0, 0, 0] }
  return { code: ADJUST_CODES[adj.kind], a: [0, 0, 0, 0], b: [0, 0, 0, 0] }
}

export interface ViewState {
  readonly zoom: number
  readonly panX: number
  readonly panY: number
  readonly dpr: number
  readonly selectionOffset: readonly [number, number]
  readonly cursor: { x: number; y: number; radius: number } | null
  readonly line: { x0: number; y0: number; x1: number; y1: number } | null
  readonly time: number
}

const META_STRIDE = 48
const BACKGROUND: readonly [number, number, number] = [0x28 / 255, 0x28 / 255, 0x28 / 255]

export function union(a: Rect | null, b: Rect | null): Rect | null {
  if (!a) return b
  if (!b) return a
  const x = Math.min(a.x, b.x)
  const y = Math.min(a.y, b.y)
  return { x, y, w: Math.max(a.x + a.w, b.x + b.w) - x, h: Math.max(a.y + a.h, b.y + b.h) - y }
}

export function clipRect(r: Rect, width: number, height: number): Rect | null {
  const x = Math.max(0, Math.floor(r.x))
  const y = Math.max(0, Math.floor(r.y))
  const x2 = Math.min(width, Math.ceil(r.x + r.w))
  const y2 = Math.min(height, Math.ceil(r.y + r.h))
  return x2 > x && y2 > y ? { x, y, w: x2 - x, h: y2 - y } : null
}

export class GpuEngine {
  readonly device: GPUDevice
  readonly format: GPUTextureFormat
  readonly info: GpuInfo
  readonly stampPipeline: GPUComputePipeline
  readonly compositePipeline: GPUComputePipeline
  readonly bakePipeline: GPUComputePipeline
  readonly adjustPipeline: GPUComputePipeline
  readonly maskBakePipeline: GPURenderPipeline
  readonly displayPipeline: GPURenderPipeline
  readonly sampler: GPUSampler
  lost: string | null = null

  private constructor(device: GPUDevice, info: GpuInfo) {
    this.device = device
    this.info = info
    this.format = navigator.gpu.getPreferredCanvasFormat()
    const compute = (code: string, label: string) =>
      device.createComputePipeline({ label, layout: 'auto', compute: { module: device.createShaderModule({ label, code }), entryPoint: 'main' } })
    this.stampPipeline = compute(STAMP, 'stamp')
    this.compositePipeline = compute(COMPOSITE, 'composite')
    this.bakePipeline = compute(BAKE, 'bake')
    this.adjustPipeline = compute(ADJUST, 'adjust')
    const display = device.createShaderModule({ label: 'display', code: DISPLAY })
    this.displayPipeline = device.createRenderPipeline({
      label: 'display',
      layout: 'auto',
      vertex: { module: display, entryPoint: 'vs' },
      fragment: { module: display, entryPoint: 'fs', targets: [{ format: this.format }] },
      primitive: { topology: 'triangle-list' },
    })
    const maskBake = device.createShaderModule({ label: 'mask bake', code: MASK_BAKE })
    this.maskBakePipeline = device.createRenderPipeline({
      label: 'mask bake',
      layout: 'auto',
      vertex: { module: maskBake, entryPoint: 'vs' },
      fragment: { module: maskBake, entryPoint: 'fs', targets: [{ format: 'r8unorm' }] },
      primitive: { topology: 'triangle-list' },
    })
    this.sampler = device.createSampler({ magFilter: 'linear', minFilter: 'linear' })
    device.lost.then((info) => {
      this.lost = `${info.reason}: ${info.message}`
      console.log(`[gpu] device lost ${this.lost}`)
    })
    device.addEventListener('uncapturederror', (event) => console.log(`[gpu] error ${(event as GPUUncapturedErrorEvent).error.message}`))
  }

  static async create(): Promise<GpuEngine | string> {
    if (!('gpu' in navigator) || !navigator.gpu) return 'navigator.gpu is not available'
    const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' })
    if (!adapter) return 'no WebGPU adapter'
    const limits = adapter.limits
    const device = await adapter.requestDevice({
      requiredLimits: {
        maxStorageBufferBindingSize: limits.maxStorageBufferBindingSize,
        maxBufferSize: limits.maxBufferSize,
        maxTextureDimension2D: limits.maxTextureDimension2D,
        maxTextureArrayLayers: limits.maxTextureArrayLayers,
      },
    })
    const adapterInfo = (adapter as GPUAdapter & { info?: GPUAdapterInfo }).info
    const info: GpuInfo = {
      adapter: [adapterInfo?.vendor, adapterInfo?.architecture, adapterInfo?.description].map((v) => v?.replace(/\(\s*\)/g, '').trim()).filter(Boolean).join(' ') || 'unknown',
      features: [...adapter.features].sort(),
      maxTexture: device.limits.maxTextureDimension2D,
      maxStorageBinding: device.limits.maxStorageBufferBindingSize,
      maxBuffer: device.limits.maxBufferSize,
    }
    return new GpuEngine(device, info)
  }
}

interface PendingStamp {
  dabs: number[]
  rect: Rect | null
}

export class DocGpu {
  readonly engine: GpuEngine
  readonly width: number
  readonly height: number
  #layers: GPUTexture
  #masks: GPUTexture
  readonly #maskScratch: GPUTexture
  #float: FloatMove | null = null
  #hidden: string | null = null
  #capacity: number
  readonly #slots = new Map<string, number>()
  readonly #free: number[] = []
  readonly #composite: GPUTexture
  readonly #scratch: GPUTexture
  readonly #mask: GPUBuffer
  readonly #lut: GPUBuffer
  readonly #selection: GPUTexture
  #selBounds: Rect | null = null
  #metaBuffer: GPUBuffer
  #dabBuffer: GPUBuffer
  readonly #stampUniform: GPUBuffer
  readonly #compositeUniform: GPUBuffer
  readonly #bakeUniform: GPUBuffer
  readonly #viewUniform: GPUBuffer
  #order: LayerGpuMeta[] = []
  #activeId: string | null = null
  #transforms = new Map<string, { inverse: readonly number[]; smooth: boolean }>()
  #stroke: StrokeStyle | null = null
  #adjust: { id: string; adj: Adjustment } | null = null
  #strokeRect: Rect | null = null
  #pending: PendingStamp = { dabs: [], rect: null }
  #dirty: Rect | null = null
  #context: GPUCanvasContext | null = null
  #canvas: HTMLCanvasElement | null = null

  constructor(engine: GpuEngine, width: number, height: number) {
    const device = engine.device
    this.engine = engine
    this.width = width
    this.height = height
    this.#capacity = 4
    this.#layers = this.#createLayers(this.#capacity)
    this.#masks = this.#createMasks(this.#capacity)
    this.#maskScratch = device.createTexture({ label: 'mask scratch', size: { width, height }, format: 'r8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST })
    this.#composite = device.createTexture({
      label: 'composite',
      size: { width, height },
      format: 'rgba8unorm',
      usage: GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_SRC,
    })
    this.#scratch = device.createTexture({
      label: 'scratch',
      size: { width, height },
      format: 'rgba8unorm',
      usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST,
    })
    this.#selection = device.createTexture({
      label: 'selection',
      size: { width, height },
      format: 'r8unorm',
      usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST,
    })
    this.#lut = device.createBuffer({ label: 'curves lut', size: 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#mask = device.createBuffer({ label: 'mask', size: width * height * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#metaBuffer = device.createBuffer({ label: 'metas', size: META_STRIDE * 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dabBuffer = device.createBuffer({ label: 'dabs', size: 8 * 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    const uniform = (label: string, size: number) => device.createBuffer({ label, size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#stampUniform = uniform('stamp', 64)
    this.#compositeUniform = uniform('composite', 160)
    this.#bakeUniform = uniform('bake', 64)
    this.#viewUniform = uniform('view', 128)
  }

  get memoryBytes(): number {
    return this.width * this.height * 4 * (this.#capacity + 2) + this.width * this.height * (6 + this.#capacity)
  }

  attach(canvas: HTMLCanvasElement): void {
    if (this.#canvas === canvas) return
    const context = canvas.getContext('webgpu')
    if (!context) throw new Error('canvas.getContext("webgpu") returned null')
    context.configure({ device: this.engine.device, format: this.engine.format, alphaMode: 'opaque' })
    this.#context = context
    this.#canvas = canvas
  }

  destroy(): void {
    this.#layers.destroy()
    this.#masks.destroy()
    this.#maskScratch.destroy()
    this.#composite.destroy()
    this.#scratch.destroy()
    this.#mask.destroy()
    this.#selection.destroy()
    this.#metaBuffer.destroy()
    this.#dabBuffer.destroy()
  }

  #createLayers(capacity: number): GPUTexture {
    return this.engine.device.createTexture({
      label: `layers x${capacity}`,
      size: { width: this.width, height: this.height, depthOrArrayLayers: capacity },
      format: 'rgba8unorm',
      usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.STORAGE_BINDING,
    })
  }

  #createMasks(capacity: number): GPUTexture {
    return this.engine.device.createTexture({
      label: `masks x${capacity}`,
      size: { width: this.width, height: this.height, depthOrArrayLayers: capacity },
      format: 'r8unorm',
      usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.RENDER_ATTACHMENT,
    })
  }

  uploadMask(id: string, rect: Rect, bytes: Uint8Array): void {
    const slot = this.slotOf(id)
    this.engine.device.queue.writeTexture(
      { texture: this.#masks, origin: { x: rect.x, y: rect.y, z: slot } },
      bytes as Uint8Array<ArrayBuffer>,
      { bytesPerRow: rect.w, rowsPerImage: rect.h },
      { width: rect.w, height: rect.h, depthOrArrayLayers: 1 },
    )
    this.markDirty(rect)
  }

  async readMask(id: string, rect: Rect): Promise<Uint8Array> {
    const device = this.engine.device
    const bytesPerRow = Math.ceil(rect.w / 256) * 256
    const buffer = device.createBuffer({ size: bytesPerRow * rect.h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
    const encoder = device.createCommandEncoder({ label: 'mask readback' })
    encoder.copyTextureToBuffer({ texture: this.#masks, origin: { x: rect.x, y: rect.y, z: this.#slots.get(id) ?? 0 } }, { buffer, bytesPerRow, rowsPerImage: rect.h }, { width: rect.w, height: rect.h, depthOrArrayLayers: 1 })
    device.queue.submit([encoder.finish()])
    await buffer.mapAsync(GPUMapMode.READ)
    const mapped = new Uint8Array(buffer.getMappedRange())
    const out = new Uint8Array(rect.w * rect.h)
    for (let y = 0; y < rect.h; y++) out.set(mapped.subarray(y * bytesPerRow, y * bytesPerRow + rect.w), y * rect.w)
    buffer.unmap()
    buffer.destroy()
    return out
  }

  setHidden(id: string | null): void {
    if (this.#hidden === id) return
    this.#hidden = id
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setFloat(move: FloatMove | null): void {
    this.#float = move
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  slotOf(id: string): number {
    const existing = this.#slots.get(id)
    if (existing !== undefined) return existing
    let slot = this.#free.pop()
    if (slot === undefined) {
      slot = this.#slots.size
      if (slot >= this.#capacity) this.#grow(this.#capacity * 2)
    }
    this.#slots.set(id, slot)
    return slot
  }

  release(id: string): void {
    const slot = this.#slots.get(id)
    if (slot === undefined) return
    this.#slots.delete(id)
    this.#free.push(slot)
  }

  #grow(capacity: number): void {
    const device = this.engine.device
    const next = this.#createLayers(capacity)
    const encoder = device.createCommandEncoder({ label: 'grow layers' })
    const nextMasks = this.#createMasks(capacity)
    encoder.copyTextureToTexture({ texture: this.#layers }, { texture: next }, { width: this.width, height: this.height, depthOrArrayLayers: this.#capacity })
    encoder.copyTextureToTexture({ texture: this.#masks }, { texture: nextMasks }, { width: this.width, height: this.height, depthOrArrayLayers: this.#capacity })
    device.queue.submit([encoder.finish()])
    this.#layers.destroy()
    this.#masks.destroy()
    this.#layers = next
    this.#masks = nextMasks
    this.#capacity = capacity
  }

  upload(id: string, rect: Rect, rgba: Uint8Array): void {
    const slot = this.slotOf(id)
    this.engine.device.queue.writeTexture(
      { texture: this.#layers, origin: { x: rect.x, y: rect.y, z: slot } },
      rgba as Uint8Array<ArrayBuffer>,
      { bytesPerRow: rect.w * 4, rowsPerImage: rect.h },
      { width: rect.w, height: rect.h, depthOrArrayLayers: 1 },
    )
    this.markDirty(rect)
  }

  clearLayer(id: string): void {
    const slot = this.slotOf(id)
    const rowBytes = this.width * 4
    const rows = Math.max(1, Math.floor((4 * 1024 * 1024) / rowBytes))
    const zeros = new Uint8Array(rowBytes * rows)
    for (let y = 0; y < this.height; y += rows) {
      const h = Math.min(rows, this.height - y)
      this.engine.device.queue.writeTexture(
        { texture: this.#layers, origin: { x: 0, y, z: slot } },
        zeros,
        { bytesPerRow: rowBytes, rowsPerImage: h },
        { width: this.width, height: h, depthOrArrayLayers: 1 },
      )
    }
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setLayers(order: readonly LayerGpuMeta[], activeId: string | null): void {
    const changed =
      order.length !== this.#order.length ||
      order.some((m, i) => {
        const o = this.#order[i]
        return !o || o.id !== m.id || o.visible !== m.visible || o.opacity !== m.opacity || o.mode !== m.mode || o.mask !== m.mask
      })
    this.#order = [...order]
    this.#activeId = activeId
    for (const meta of order) this.slotOf(meta.id)
    if (changed) this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setOffset(id: string, dx: number, dy: number): void {
    if (dx === 0 && dy === 0) this.setTransform(id, null)
    else this.setTransform(id, [1, 0, 0, 1, -dx, -dy], false)
  }

  setTransform(id: string, inverse: readonly number[] | null, smooth = true): void {
    const before = this.#transforms.get(id)
    if (!inverse && !before) return
    if (inverse && before && before.smooth === smooth && inverse.every((v, i) => v === before.inverse[i])) return
    if (inverse) this.#transforms.set(id, { inverse, smooth })
    else this.#transforms.delete(id)
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  get selectionBounds(): Rect | null {
    return this.#selBounds
  }

  setSelection(rect: Rect | null, bytes?: Uint8Array): void {
    const queue = this.engine.device.queue
    const old = this.#selBounds
    if (old) {
      queue.writeTexture({ texture: this.#selection, origin: { x: old.x, y: old.y } }, new Uint8Array(old.w * old.h), { bytesPerRow: old.w, rowsPerImage: old.h }, { width: old.w, height: old.h })
    }
    this.#selBounds = rect && bytes ? clipRect(rect, this.width, this.height) : null
    const b = this.#selBounds
    if (b && bytes) {
      queue.writeTexture({ texture: this.#selection, origin: { x: b.x, y: b.y } }, bytes as Uint8Array<ArrayBuffer>, { bytesPerRow: b.w, rowsPerImage: b.h }, { width: b.w, height: b.h })
    }
  }

  #writeLut(adj: Adjustment | null): void {
    if (adj?.lut) this.engine.device.queue.writeBuffer(this.#lut, 0, new Float32Array(adj.lut))
  }

  setAdjust(id: string | null, adj: Adjustment | null): void {
    this.#writeLut(adj)
    this.#adjust = id && adj ? { id, adj } : null
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  bakeAdjust(id: string, rect: Rect, adj: Adjustment): void {
    const slot = this.#slots.get(id)
    let r = clipRect(rect, this.width, this.height)
    if (r && this.#selBounds) r = clipRect(intersect(r, this.#selBounds), this.width, this.height)
    if (slot === undefined || !r) return
    const device = this.engine.device
    this.#writeLut(adj)
    const encoder = device.createCommandEncoder({ label: 'adjust' })
    encoder.copyTextureToTexture({ texture: this.#layers, origin: { x: r.x, y: r.y, z: slot } }, { texture: this.#scratch }, { width: r.w, height: r.h, depthOrArrayLayers: 1 })
    const u = adjustUniform(adj)
    const data = new ArrayBuffer(64)
    const ui = new Uint32Array(data)
    const f = new Float32Array(data)
    ui.set([r.x, r.y, r.w, r.h, u.code, this.#selBounds ? 1 : 0], 0)
    f.set(u.a, 8)
    f.set(u.b, 12)
    const uniform = device.createBuffer({ label: 'adjust', size: 64, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(uniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'adjust' })
    pass.setPipeline(this.engine.adjustPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.adjustPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: this.#scratch.createView() },
          { binding: 1, resource: this.#layers.createView({ dimension: '2d', baseArrayLayer: slot, arrayLayerCount: 1 }) },
          { binding: 2, resource: { buffer: uniform } },
          { binding: 3, resource: this.#selection.createView() },
          { binding: 7, resource: { buffer: this.#lut } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(r.w / 8), Math.ceil(r.h / 8))
    pass.end()
    device.queue.submit([encoder.finish()])
    uniform.destroy()
    this.markDirty(r)
  }

  markDirty(rect: Rect): void {
    const clipped = clipRect(rect, this.width, this.height)
    if (clipped) this.#dirty = union(this.#dirty, clipped)
  }

  get stroking(): boolean {
    return this.#stroke !== null
  }

  beginStroke(style: StrokeStyle): void {
    this.#stroke = style
    this.#strokeRect = null
    this.#pending = { dabs: [], rect: null }
  }

  addDabs(dabs: readonly number[]): void {
    const stroke = this.#stroke
    if (!stroke || dabs.length === 0) return
    const r = Math.max(stroke.size / 2, 0.5)
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = 0; i < dabs.length; i += 2) {
      const x = dabs[i]!
      const y = dabs[i + 1]!
      this.#pending.dabs.push(x, y)
      x0 = Math.min(x0, x - r)
      y0 = Math.min(y0, y - r)
      x1 = Math.max(x1, x + r)
      y1 = Math.max(y1, y + r)
    }
    let rect = clipRect({ x: x0, y: y0, w: x1 - x0, h: y1 - y0 }, this.width, this.height)
    if (rect && stroke.clip) rect = clipRect(intersect(rect, stroke.clip), this.width, this.height)
    if (rect && this.#selBounds) rect = clipRect(intersect(rect, this.#selBounds), this.width, this.height)
    this.#pending.rect = union(this.#pending.rect, rect)
  }

  endStroke(): Rect | null {
    const stroke = this.#stroke
    if (!stroke) return null
    const device = this.engine.device
    const encoder = device.createCommandEncoder({ label: 'end stroke' })
    this.#encodeStamps(encoder)
    const rect = this.#strokeRect
    const slot = this.#activeId ? this.#slots.get(this.#activeId) : undefined
    if (rect && slot !== undefined && stroke.target === 'mask') {
      encoder.copyTextureToTexture({ texture: this.#masks, origin: { x: rect.x, y: rect.y, z: slot } }, { texture: this.#maskScratch }, { width: rect.w, height: rect.h, depthOrArrayLayers: 1 })
      const data = new ArrayBuffer(32)
      const u = new Uint32Array(data)
      const f = new Float32Array(data)
      u.set([rect.x, rect.y, this.width, this.#selBounds ? 1 : 0], 0)
      f[4] = stroke.opacity
      f[5] = grayOf(stroke.color)
      device.queue.writeBuffer(this.#bakeUniform, 0, data)
      const pass = encoder.beginRenderPass({
        label: 'mask bake',
        colorAttachments: [{ view: this.#masks.createView({ dimension: '2d', baseArrayLayer: slot, arrayLayerCount: 1 }), loadOp: 'load', storeOp: 'store' }],
      })
      pass.setPipeline(this.engine.maskBakePipeline)
      pass.setBindGroup(
        0,
        device.createBindGroup({
          layout: this.engine.maskBakePipeline.getBindGroupLayout(0),
          entries: [
            { binding: 0, resource: this.#maskScratch.createView() },
            { binding: 1, resource: { buffer: this.#mask } },
            { binding: 2, resource: { buffer: this.#bakeUniform, size: 32 } },
            { binding: 3, resource: this.#selection.createView() },
          ],
        }),
      )
      pass.setScissorRect(rect.x, rect.y, rect.w, rect.h)
      pass.draw(3)
      pass.end()
      encoder.clearBuffer(this.#mask)
      this.markDirty(rect)
    } else if (rect && slot !== undefined) {
      encoder.copyTextureToTexture(
        { texture: this.#layers, origin: { x: rect.x, y: rect.y, z: slot } },
        { texture: this.#scratch },
        { width: rect.w, height: rect.h, depthOrArrayLayers: 1 },
      )
      const data = new ArrayBuffer(64)
      const u = new Uint32Array(data)
      const f = new Float32Array(data)
      u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, stroke.tool === 'eraser' ? 2 : 1], 0)
      f[7] = stroke.opacity
      f.set([stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1], 8)
      u[12] = this.#selBounds ? 1 : 0
      device.queue.writeBuffer(this.#bakeUniform, 0, data)
      const pass = encoder.beginComputePass({ label: 'bake' })
      pass.setPipeline(this.engine.bakePipeline)
      pass.setBindGroup(
        0,
        device.createBindGroup({
          layout: this.engine.bakePipeline.getBindGroupLayout(0),
          entries: [
            { binding: 0, resource: this.#scratch.createView() },
            { binding: 1, resource: { buffer: this.#mask } },
            { binding: 2, resource: this.#layers.createView({ dimension: '2d', baseArrayLayer: slot, arrayLayerCount: 1 }) },
            { binding: 3, resource: { buffer: this.#bakeUniform } },
            { binding: 4, resource: this.#selection.createView() },
          ],
        }),
      )
      pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
      pass.end()
      this.markDirty(rect)
    }
    device.queue.submit([encoder.finish()])
    this.#stroke = null
    this.#strokeRect = null
    return rect
  }

  #encodeStamps(encoder: GPUCommandEncoder): void {
    const stroke = this.#stroke
    const pending = this.#pending
    if (!stroke || pending.dabs.length === 0 || !pending.rect) {
      this.#pending = { dabs: [], rect: null }
      return
    }
    const device = this.engine.device
    const rect = pending.rect
    const count = pending.dabs.length / 2
    const bytes = pending.dabs.length * 4
    if (this.#dabBuffer.size < bytes) {
      this.#dabBuffer.destroy()
      this.#dabBuffer = device.createBuffer({ label: 'dabs', size: Math.max(bytes, this.#dabBuffer.size * 2), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    device.queue.writeBuffer(this.#dabBuffer, 0, new Float32Array(pending.dabs))
    const r = Math.max(stroke.size / 2, 0.5)
    const inner = Math.min(stroke.hardness, Math.max(0, 1 - 1 / r))
    const clip = stroke.clip ?? { x: 0, y: 0, w: this.width, h: this.height }
    const data = new ArrayBuffer(64)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i = new Int32Array(data)
    u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, count], 0)
    f[7] = r
    f[8] = inner
    f[9] = stroke.flow
    i.set([Math.floor(clip.x), Math.floor(clip.y), Math.ceil(clip.x + clip.w), Math.ceil(clip.y + clip.h)], 10)
    device.queue.writeBuffer(this.#stampUniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'stamp' })
    pass.setPipeline(this.engine.stampPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.stampPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: { buffer: this.#mask } },
          { binding: 1, resource: { buffer: this.#dabBuffer, size: bytes } },
          { binding: 2, resource: { buffer: this.#stampUniform } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
    pass.end()
    this.#strokeRect = union(this.#strokeRect, rect)
    this.markDirty(rect)
    this.#pending = { dabs: [], rect: null }
  }

  #encodeComposite(encoder: GPUCommandEncoder): void {
    const dirty = this.#dirty
    if (!dirty) return
    this.#dirty = null
    const device = this.engine.device
    const count = this.#order.length
    const metaBytes = Math.max(1, count) * META_STRIDE
    if (this.#metaBuffer.size < metaBytes) {
      this.#metaBuffer.destroy()
      this.#metaBuffer = device.createBuffer({ label: 'metas', size: metaBytes * 2, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    const metas = new ArrayBuffer(metaBytes)
    const mf = new Float32Array(metas)
    const mu = new Uint32Array(metas)
    let activeIndex = 0xffffffff
    this.#order.forEach((meta, index) => {
      const base = (index * META_STRIDE) / 4
      const transform = this.#transforms.get(meta.id)
      const inv = transform?.inverse ?? [1, 0, 0, 1, 0, 0]
      mf[base] = meta.opacity
      mu[base + 1] = meta.mode
      mu[base + 2] = meta.visible && meta.id !== this.#hidden ? 1 : 0
      mu[base + 3] = this.#slots.get(meta.id) ?? 0
      mf.set([inv[0]!, inv[1]!, inv[2]!, inv[3]!, inv[4]!, inv[5]!], base + 4)
      mu[base + 10] = transform?.smooth ? 1 : 0
      mu[base + 11] = meta.mask
      if (meta.id === this.#activeId) activeIndex = index
    })
    device.queue.writeBuffer(this.#metaBuffer, 0, metas)
    const stroke = this.#stroke
    const data = new ArrayBuffer(160)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i32 = new Int32Array(data)
    const onMask = stroke?.target === 'mask'
    u.set([dirty.x, dirty.y, dirty.w, dirty.h, this.width, this.height, count, activeIndex, stroke ? (onMask ? 1 : stroke.tool === 'eraser' ? 2 : 1) : 0], 0)
    u[28] = onMask ? 1 : 0
    if (stroke && onMask) f[29] = grayOf(stroke.color)
    const float = this.#float
    if (float) {
      u[30] = 1
      u[31] = float.fill ? 1 : 0
      i32[32] = float.dx
      i32[33] = float.dy
      if (float.fill) f.set(float.fill.map((v) => v / 255), 36)
    }
    const adjust = this.#adjust
    if (adjust && adjust.id === this.#activeId) {
      const au = adjustUniform(adjust.adj)
      u[16] = au.code
      f.set(au.a, 20)
      f.set(au.b, 24)
    }
    f[9] = stroke?.opacity ?? 0
    u[10] = this.#selBounds ? 1 : 0
    if (stroke) f.set([stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1], 12)
    device.queue.writeBuffer(this.#compositeUniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'composite' })
    pass.setPipeline(this.engine.compositePipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.compositePipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: this.#layers.createView({ dimension: '2d-array' }) },
          { binding: 1, resource: { buffer: this.#metaBuffer } },
          { binding: 2, resource: { buffer: this.#mask } },
          { binding: 3, resource: this.#composite.createView() },
          { binding: 4, resource: { buffer: this.#compositeUniform } },
          { binding: 5, resource: this.#selection.createView() },
          { binding: 6, resource: this.#masks.createView({ dimension: '2d-array' }) },
          { binding: 7, resource: { buffer: this.#lut } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(dirty.w / 8), Math.ceil(dirty.h / 8))
    pass.end()
  }

  frame(view: ViewState): void {
    const context = this.#context
    const canvas = this.#canvas
    if (!context || !canvas || canvas.width === 0 || canvas.height === 0) return
    const t0 = performance.now()
    const device = this.engine.device
    const encoder = device.createCommandEncoder({ label: 'frame' })
    this.#encodeStamps(encoder)
    this.#encodeComposite(encoder)
    const data = new ArrayBuffer(128)
    const f = new Float32Array(data)
    const u = new Uint32Array(data)
    const sel = this.#selBounds
    f.set([canvas.width, canvas.height, this.width, this.height, view.panX, view.panY, view.zoom, view.dpr], 0)
    if (sel) f.set([sel.x, sel.y, sel.x + sel.w, sel.y + sel.h], 8)
    if (view.cursor) f.set([view.cursor.x, view.cursor.y, view.cursor.radius], 12)
    f[15] = view.time
    f.set([BACKGROUND[0], BACKGROUND[1], BACKGROUND[2], 1], 16)
    u[20] = sel ? 1 : 0
    u[21] = view.cursor ? 1 : 0
    u[22] = view.line ? 1 : 0
    if (view.line) f.set([view.line.x0, view.line.y0, view.line.x1, view.line.y1], 24)
    f.set(view.selectionOffset, 28)
    device.queue.writeBuffer(this.#viewUniform, 0, data)
    const pass = encoder.beginRenderPass({
      label: 'display',
      colorAttachments: [{ view: context.getCurrentTexture().createView(), loadOp: 'clear', storeOp: 'store', clearValue: { r: 0, g: 0, b: 0, a: 1 } }],
    })
    pass.setPipeline(this.engine.displayPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.displayPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: this.#composite.createView() },
          { binding: 1, resource: this.engine.sampler },
          { binding: 2, resource: { buffer: this.#viewUniform } },
          { binding: 3, resource: this.#selection.createView() },
        ],
      }),
    )
    pass.draw(3)
    pass.end()
    device.queue.submit([encoder.finish()])
    perf.sample('gpu:encode', performance.now() - t0)
  }

  async readPixels(source: 'composite' | { layer: string }, rect: Rect): Promise<Uint8Array> {
    const device = this.engine.device
    const bytesPerRow = Math.ceil((rect.w * 4) / 256) * 256
    const buffer = device.createBuffer({ size: bytesPerRow * rect.h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
    const encoder = device.createCommandEncoder({ label: 'readback' })
    if (source === 'composite') this.#encodeComposite(encoder)
    const texture = source === 'composite' ? this.#composite : this.#layers
    const z = source === 'composite' ? 0 : (this.#slots.get(source.layer) ?? 0)
    encoder.copyTextureToBuffer({ texture, origin: { x: rect.x, y: rect.y, z } }, { buffer, bytesPerRow, rowsPerImage: rect.h }, { width: rect.w, height: rect.h, depthOrArrayLayers: 1 })
    device.queue.submit([encoder.finish()])
    await buffer.mapAsync(GPUMapMode.READ)
    const mapped = new Uint8Array(buffer.getMappedRange())
    const out = new Uint8Array(rect.w * rect.h * 4)
    for (let y = 0; y < rect.h; y++) out.set(mapped.subarray(y * bytesPerRow, y * bytesPerRow + rect.w * 4), y * rect.w * 4)
    buffer.unmap()
    buffer.destroy()
    return out
  }
}

export function intersect(a: Rect, b: Rect): Rect {
  const x = Math.max(a.x, b.x)
  const y = Math.max(a.y, b.y)
  return { x, y, w: Math.max(0, Math.min(a.x + a.w, b.x + b.w) - x), h: Math.max(0, Math.min(a.y + a.h, b.y + b.h) - y) }
}

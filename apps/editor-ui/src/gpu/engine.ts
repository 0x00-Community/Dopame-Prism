import { perf } from '../core/perf.ts'
import type { Rect } from '../core/types.ts'
import { cellOf, LEVELS, levelRect, PageAtlas, TILE, tilesOf } from './atlas.ts'
import { ADJUST, BAKE, COMPOSITE, DISPLAY, DOWNSAMPLE, filterShader, MASK_BAKE, STAMP } from './shaders.ts'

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
const STROKE_PAGE_BYTES = 256 * 256 * 4
const STROKE_PAGES_INITIAL = 16
const LOAD_LANES = 6
const MAX_LEVEL = 4
const REGION_MARGIN = 0.25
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

export interface FilterPreview {
  kind: 'gaussian_blur' | 'unsharp_mask'
  radius: number
  amount?: number
  threshold?: number
}

const FILTER_MAX_SIGMA = 8
const FILTER_BOX_SIGMA = 2
const PASS_STRIDE = 256

export interface FilterPlan {
  level: number
  taps: number
  weights: Float32Array<ArrayBuffer>
  boxes: ReadonlyArray<readonly [number, number]> | null
}

function boxPlan(sigma: number): Array<[number, number]> {
  const d = Math.floor((sigma * 3 * Math.sqrt(2 * Math.PI)) / 4 + 0.5)
  if (d % 2 === 1) return [0, 1, 2].map(() => [(d - 1) / 2, (d - 1) / 2])
  return [
    [d / 2, d / 2 - 1],
    [d / 2 - 1, d / 2],
    [d / 2, d / 2],
  ]
}

export function filterPlan(radius: number, level: number): FilterPlan {
  const blurLevel = Math.min(LEVELS - 1, Math.max(level, Math.ceil(Math.log2(radius / FILTER_MAX_SIGMA))))
  const sigma = radius / 2 ** blurLevel
  const taps = Math.max(1, Math.ceil(3 * sigma))
  const raw: number[] = []
  for (let t = -taps; t <= taps; t++) raw.push(Math.exp(-(t * t) / (2 * sigma * sigma)))
  const sum = raw.reduce((a, b) => a + b, 0)
  const weights = new Float32Array(raw.map((v) => v / sum))
  return { level: blurLevel, taps, weights, boxes: sigma >= FILTER_BOX_SIGMA ? boxPlan(sigma) : null }
}

type FilterFormat = 'rgba32float' | 'rgba16float'
type FilterPipelines = { load: GPUComputePipeline; convolve: GPUComputePipeline; box: GPUComputePipeline; finish: GPUComputePipeline }

export class GpuEngine {
  readonly device: GPUDevice
  readonly format: GPUTextureFormat
  readonly info: GpuInfo
  readonly stampPipeline: GPUComputePipeline
  readonly compositePipeline: GPUComputePipeline
  readonly bakePipeline: GPUComputePipeline
  readonly adjustPipeline: GPUComputePipeline
  readonly downsamplePipeline: GPUComputePipeline
  readonly filterPipelines: Record<FilterFormat, FilterPipelines>
  readonly maskBakePipeline: GPURenderPipeline
  readonly displayPipeline: GPURenderPipeline
  readonly sampler: GPUSampler
  budget: GpuBudget = { basePages: 3072, levelPages: 1024 }
  probe: { x: number; y: number } | null = null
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
    this.downsamplePipeline = compute(DOWNSAMPLE, 'downsample')
    const filters = (format: FilterFormat): FilterPipelines => {
      const module = device.createShaderModule({ label: `filter ${format}`, code: filterShader(format) })
      const pass = (entryPoint: string) => device.createComputePipeline({ label: `filter ${entryPoint}`, layout: 'auto', compute: { module, entryPoint } })
      return { load: pass('load'), convolve: pass('convolve'), box: pass('box'), finish: pass('finish') }
    }
    this.filterPipelines = { rgba32float: filters('rgba32float'), rgba16float: filters('rgba16float') }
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

export type PageKind = 'pixels' | 'mask'

export type PageLoader = (layerId: string, kind: PageKind, level: number, rect: Rect) => Promise<Uint8Array | null>

export interface GpuBudget {
  readonly basePages: number
  readonly levelPages: number
}

export const DEFAULT_BUDGET: GpuBudget = { basePages: 3072, levelPages: 1024 }

interface PendingStamp {
  dabs: number[]
  rect: Rect | null
}

export class DocGpu {
  readonly engine: GpuEngine
  readonly width: number
  readonly height: number
  readonly #layers: PageAtlas
  readonly #masks: PageAtlas
  readonly #levels: GPUBuffer
  #frame = 1
  #loader: PageLoader | null = null
  #onLoaded: () => void = () => {}
  readonly #inflight = new Map<string, Promise<void>>()
  readonly #generation = new Map<string, number>()
  #queued: Array<{ key: string; run: () => Promise<void> }> = []
  #running = 0
  #float: FloatMove | null = null
  #hidden: string | null = null
  #capacity: number
  readonly #slots = new Map<string, number>()
  readonly #free: number[] = []
  #composite: GPUTexture
  #region: { level: number; x: number; y: number; w: number; h: number } | null = null
  #visible: Rect = { x: 0, y: 0, w: 1, h: 1 }
  #stroke: GPUBuffer
  readonly #strokeTable: GPUBuffer
  readonly #strokeCpu: Uint32Array<ArrayBuffer>
  #strokePages = 0
  #strokeDirty = false
  readonly #lut: GPUBuffer
  #selection: GPUTexture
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
  #strokeStyle: StrokeStyle | null = null
  #adjust: { id: string; adj: Adjustment } | null = null
  #filter: { id: string; params: FilterPreview } | null = null
  #filterTex: GPUTexture
  #filterOrigin: [number, number] = [0, 0]
  #filterOn = false
  #filterExact = false
  #filterTemps: { format: FilterFormat; w: number; h: number; a: GPUTexture; b: GPUTexture } | null = null
  readonly #filterUniform: GPUBuffer
  readonly #passUniform: GPUBuffer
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
    const budget = engine.budget
    this.#layers = new PageAtlas(device, width, height, 'rgba8unorm', 0, GPUTextureUsage.STORAGE_BINDING, this.#capacity, [budget.basePages, budget.levelPages])
    this.#masks = new PageAtlas(device, width, height, 'r8unorm', 255, GPUTextureUsage.RENDER_ATTACHMENT, this.#capacity, [Math.max(64, budget.basePages / 4), Math.max(64, budget.levelPages / 4)])
    const g = this.#layers.geometry
    const lv = new Uint32Array([g.offset[0]!, g.offset[1]!, g.offset[2]!, g.offset[3]!, g.tilesX[0]!, g.tilesX[1]!, g.tilesX[2]!, g.tilesX[3]!, g.offset[4]!, g.tilesX[4]!, g.stride, 0])
    this.#levels = device.createBuffer({ label: 'levels', size: lv.byteLength, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(this.#levels, 0, lv)
    this.#composite = this.#createComposite(1, 1)
    this.#filterTex = this.#createComposite(1, 1)
    this.#selection = this.#createSelection(1, 1)
    this.#lut = device.createBuffer({ label: 'curves lut', size: 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#stroke = this.#createStroke(STROKE_PAGES_INITIAL)
    this.#strokeCpu = new Uint32Array(this.#layers.geometry.tilesX[0]! * this.#layers.geometry.tilesY[0]!)
    this.#strokeTable = device.createBuffer({ label: 'stroke page table', size: Math.max(4, this.#strokeCpu.byteLength), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#metaBuffer = device.createBuffer({ label: 'metas', size: META_STRIDE * 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dabBuffer = device.createBuffer({ label: 'dabs', size: 8 * 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    const uniform = (label: string, size: number) => device.createBuffer({ label, size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#stampUniform = uniform('stamp', 64)
    this.#compositeUniform = uniform('composite', 192)
    this.#bakeUniform = uniform('bake', 80)
    this.#viewUniform = uniform('view', 160)
    this.#filterUniform = uniform('filter', 64)
    this.#passUniform = uniform('filter passes', PASS_STRIDE * 6)
  }

  get memoryBytes(): number {
    return this.#layers.bytes + this.#masks.bytes + this.#composite.width * this.#composite.height * 4 + this.#stroke.size + this.#selection.width * this.#selection.height
  }

  get residentPages(): { layers: number; masks: number; stroke: number; level: number; view: number } {
    return { layers: this.#layers.pagesInUse, masks: this.#masks.pagesInUse, stroke: this.#strokePages, level: this.#region?.level ?? 0, view: this.#composite.width * this.#composite.height }
  }

  get levelPages(): { layers: number; masks: number; inflight: number } {
    return { layers: this.#layers.levelPagesInUse, masks: this.#masks.levelPagesInUse, inflight: this.#inflight.size }
  }

  setLoader(loader: PageLoader, onLoaded: () => void): void {
    this.#loader = loader
    this.#onLoaded = onLoaded
  }

  #idOf(slot: number): string | null {
    for (const [id, s] of this.#slots) if (s === slot) return id
    return null
  }

  #atlas(kind: PageKind): PageAtlas {
    return kind === 'mask' ? this.#masks : this.#layers
  }

  #request(id: string, kind: PageKind, level: number, tx: number, ty: number): Promise<void> {
    const key = `${kind}:${id}:${level}:${tx}:${ty}`
    const existing = this.#inflight.get(key)
    if (existing) return existing
    const loader = this.#loader
    if (!loader) return Promise.resolve()
    const gen = this.#generation.get(`${kind}:${id}`) ?? 0
    let settle: () => void = () => {}
    const done = new Promise<void>((resolve) => (settle = resolve))
    this.#inflight.set(key, done)
    const run = async () => {
      try {
        const g = this.#atlas(kind).geometry
        const rect = { x: tx * TILE, y: ty * TILE, w: Math.min(TILE, g.width[level]! - tx * TILE), h: Math.min(TILE, g.height[level]! - ty * TILE) }
        const bytes = await loader(id, kind, level, rect)
        const slot = this.#slots.get(id)
        if (!bytes || slot === undefined || (this.#generation.get(`${kind}:${id}`) ?? 0) !== gen) return
        const atlas = this.#atlas(kind)
        if (atlas.entry(slot, level, tx, ty) !== 0xffffffff) return
        atlas.write(slot, rect, bytes, rect.w * atlas.bpp, g.width[level]!, g.height[level]!, level)
        this.#loadedBytes += bytes.byteLength
        this.markDirty(this.#toBase(rect, level))
        this.#onLoaded()
      } finally {
        this.#inflight.delete(key)
        settle()
      }
    }
    this.#queued.push({ key, run })
    this.#pump()
    return done
  }

  #pump(): void {
    while (this.#running < LOAD_LANES && this.#queued.length) {
      const job = this.#queued.shift()!
      this.#running++
      void job.run().finally(() => {
        this.#running--
        this.#pump()
      })
    }
  }

  #loadedBytes = 0

  async warm(ids: readonly string[]): Promise<void> {
    const level = LEVELS - 1
    const g = this.#layers.geometry
    const waits: Promise<void>[] = []
    for (const id of ids) {
      const slot = this.slotOf(id)
      for (const t of this.#layers.touch(slot, level, { x: 0, y: 0, w: g.width[level]!, h: g.height[level]! })) waits.push(this.#request(id, 'pixels', level, t.tx, t.ty))
    }
    await Promise.all(waits)
  }

  async settle(): Promise<number> {
    const start = this.#loadedBytes
    this.#onLoaded()
    await new Promise((r) => setTimeout(r, 0))
    while (this.#inflight.size > 0 || this.#queued.length > 0) await Promise.all([...this.#inflight.values()])
    return this.#loadedBytes - start
  }

  #toBase(rect: Rect, level: number): Rect {
    const n = 2 ** level
    return { x: rect.x * n, y: rect.y * n, w: rect.w * n, h: rect.h * n }
  }

  #residency(): void {
    const region = this.#region
    if (!region) return
    this.#frame++
    this.#layers.frame = this.#frame
    this.#masks.frame = this.#frame
    const rect = this.#visible
    for (const meta of this.#order) {
      if (!meta.visible) continue
      const slot = this.#slots.get(meta.id)
      if (slot === undefined) continue
      const transformed = this.#transforms.has(meta.id)
      const want = transformed ? { x: 0, y: 0, w: this.#layers.geometry.width[region.level]!, h: this.#layers.geometry.height[region.level]! } : rect
      for (const t of this.#layers.touch(slot, region.level, want)) void this.#request(meta.id, 'pixels', region.level, t.tx, t.ty)
      this.#layers.touch(slot, LEVELS - 1, levelRect(this.#toBase(want, region.level), LEVELS - 1))
      if (this.#filter?.id === meta.id) {
        const plan = filterPlan(this.#filter.params.radius, region.level)
        const margin = plan.taps * 2 ** (plan.level - region.level)
        const around = { x: want.x - margin, y: want.y - margin, w: want.w + 2 * margin, h: want.h + 2 * margin }
        const rect = levelRect(this.#toBase(around, region.level), plan.level)
        for (const t of this.#layers.touch(slot, plan.level, rect)) void this.#request(meta.id, 'pixels', plan.level, t.tx, t.ty)
      }
      if (meta.mask) for (const t of this.#masks.touch(slot, region.level, want)) void this.#request(meta.id, 'mask', region.level, t.tx, t.ty)
    }
    this.#layers.trim()
    this.#masks.trim()
  }

  #resident(kind: PageKind, id: string, rect: Rect): Promise<void> {
    const slot = this.#slots.get(id)
    if (slot === undefined) return Promise.resolve()
    const atlas = this.#atlas(kind)
    const missing = atlas.touch(slot, 0, rect)
    atlas.pin(slot, rect)
    return Promise.all(missing.map((t) => this.#request(id, kind, 0, t.tx, t.ty))).then(() => undefined)
  }

  invalidate(id: string, rect: Rect, bounds: Rect | null, kind: PageKind = 'pixels'): void {
    const slot = this.slotOf(id)
    const key = `${kind}:${id}`
    this.#generation.set(key, (this.#generation.get(key) ?? 0) + 1)
    this.#atlas(kind).markMissing(slot, rect, bounds)
    this.markDirty(rect)
  }

  residentRects(id: string, rect: Rect, kind: PageKind = 'pixels'): Array<{ level: number; rect: Rect }> {
    const slot = this.#slots.get(id)
    if (slot === undefined) return []
    const atlas = this.#atlas(kind)
    const levels = [0, ...(this.#region && this.#region.level > 0 ? [this.#region.level] : [])]
    const out: Array<{ level: number; rect: Rect }> = []
    for (const level of levels) {
      const g = atlas.geometry
      for (const t of tilesOf(levelRect(rect, level), g.width[level]!, g.height[level]!)) {
        const e = atlas.entry(slot, level, t.tx, t.ty)
        const x = t.tx * TILE
        const y = t.ty * TILE
        if (e !== 0 && e !== 0xffffffff) out.push({ level, rect: { x, y, w: Math.min(TILE, g.width[level]! - x), h: Math.min(TILE, g.height[level]! - y) } })
      }
    }
    return out
  }

  uploadAt(id: string, kind: PageKind, level: number, rect: Rect, bytes: Uint8Array): void {
    const atlas = this.#atlas(kind)
    const g = atlas.geometry
    atlas.write(this.slotOf(id), rect, bytes, rect.w * atlas.bpp, g.width[level]!, g.height[level]!, level)
    this.markDirty(this.#toBase(rect, level))
  }

  dropLevels(id: string, rect: Rect, keep: readonly number[], kind: PageKind = 'pixels'): void {
    const slot = this.#slots.get(id)
    if (slot === undefined) return
    const atlas = this.#atlas(kind)
    for (let level = 0; level < LEVELS; level++) if (!keep.includes(level)) atlas.markMissing(slot, rect, { x: 0, y: 0, w: this.width, h: this.height }, level)
  }

  unpin(id: string): void {
    const slot = this.#slots.get(id)
    if (slot === undefined) return
    this.#layers.unpin(slot)
    this.#masks.unpin(slot)
  }

  get displayLevel(): number {
    return this.#region?.level ?? 0
  }

  #downsample(encoder: GPUCommandEncoder, kind: PageKind, slot: number, rect: Rect): void {
    const atlas = this.#atlas(kind)
    const device = this.engine.device
    for (let level = 1; level < LEVELS; level++) {
      const r = levelRect(rect, level)
      if (atlas.claimLevel(slot, level, r).length === 0) continue
      const data = new ArrayBuffer(48)
      const u = new Uint32Array(data)
      const f = new Float32Array(data)
      u.set([r.x, r.y, r.w, r.h, this.width, this.height, slot, level, kind === 'mask' ? 1 : 0], 0)
      f[9] = kind === 'mask' ? 1 : 0
      const uniform = device.createBuffer({ label: 'downsample', size: 48, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
      device.queue.writeBuffer(uniform, 0, data)
      this.#retired.push(uniform)
      const pass = encoder.beginComputePass({ label: 'downsample' })
      pass.setPipeline(this.engine.downsamplePipeline)
      pass.setBindGroup(
        0,
        device.createBindGroup({
          layout: this.engine.downsamplePipeline.getBindGroupLayout(0),
          entries: [
            { binding: 0, resource: atlas.texture.createView({ dimension: '2d-array' }) },
            { binding: 1, resource: atlas.levelTexture.createView({ dimension: '2d-array' }) },
            { binding: 2, resource: { buffer: atlas.table } },
            { binding: 3, resource: { buffer: uniform } },
            { binding: 4, resource: { buffer: this.#levels } },
          ],
        }),
      )
      pass.dispatchWorkgroups(Math.ceil(r.w / 8), Math.ceil(r.h / 8))
      pass.end()
    }
  }

  #downsampleNow(kind: PageKind, slot: number, rect: Rect): void {
    const encoder = this.engine.device.createCommandEncoder({ label: 'downsample' })
    this.#downsample(encoder, kind, slot, rect)
    this.#submit(encoder)
  }

  #createComposite(width: number, height: number): GPUTexture {
    return this.engine.device.createTexture({
      label: `composite ${width}x${height}`,
      size: { width, height },
      format: 'rgba8unorm',
      usage: GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_SRC,
    })
  }

  #updateRegion(view: ViewState, cw: number, ch: number): void {
    const s = view.zoom * view.dpr
    const level = Math.max(0, Math.min(MAX_LEVEL, Math.floor(Math.log2(1 / s) + 1e-9)))
    const n = 2 ** level
    const lw = Math.ceil(this.width / n)
    const lh = Math.ceil(this.height / n)
    const clampTo = (v: number, hi: number) => Math.max(0, Math.min(hi, v))
    let x0 = clampTo(Math.floor(-view.panX / s / n), lw)
    let y0 = clampTo(Math.floor(-view.panY / s / n), lh)
    let x1 = clampTo(Math.ceil((cw - view.panX) / s / n), lw)
    let y1 = clampTo(Math.ceil((ch - view.panY) / s / n), lh)
    if (x1 <= x0 || y1 <= y0) [x0, y0, x1, y1] = [0, 0, Math.min(1, lw), Math.min(1, lh)]
    this.#visible = { x: x0, y: y0, w: x1 - x0, h: y1 - y0 }
    const r = this.#region
    if (r && r.level === level && x0 >= r.x && y0 >= r.y && x1 <= r.x + r.w && y1 <= r.y + r.h) return
    const mx = Math.ceil((x1 - x0) * REGION_MARGIN) + 64
    const my = Math.ceil((y1 - y0) * REGION_MARGIN) + 64
    const x = Math.max(0, x0 - mx)
    const y = Math.max(0, y0 - my)
    const next = { level, x, y, w: Math.min(lw, x1 + mx) - x, h: Math.min(lh, y1 + my) - y }
    if (this.#composite.width !== next.w || this.#composite.height !== next.h) {
      this.#composite.destroy()
      this.#composite = this.#createComposite(next.w, next.h)
    }
    this.#region = next
    this.#dirty = { x: 0, y: 0, w: this.width, h: this.height }
    perf.span('gpu', 'region', 0, { level, w: next.w, h: next.h, base: this.#layers.pagesInUse, levels: this.#layers.levelPagesInUse, budget: this.engine.budget })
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
    this.#levels.destroy()
    this.#composite.destroy()
    this.#filterTex.destroy()
    this.#filterUniform.destroy()
    this.#passUniform.destroy()
    this.#dropFilterTemps()
    this.#stroke.destroy()
    this.#strokeTable.destroy()
    this.#selection.destroy()
    this.#metaBuffer.destroy()
    this.#dabBuffer.destroy()
  }

  #createSelection(width: number, height: number): GPUTexture {
    return this.engine.device.createTexture({ label: 'selection', size: { width, height }, format: 'r8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST })
  }

  #createStroke(pages: number): GPUBuffer {
    return this.engine.device.createBuffer({ label: `stroke x${pages}`, size: pages * STROKE_PAGE_BYTES, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC })
  }

  #scratch(rect: Rect, format: 'rgba8unorm' | 'r8unorm'): GPUTexture {
    return this.engine.device.createTexture({ label: `${format} scratch`, size: { width: rect.w, height: rect.h }, format, usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST })
  }

  #copyRegion(encoder: GPUCommandEncoder, atlas: PageAtlas, slot: number, rect: Rect, dst: GPUTexture): void {
    atlas.copyOut(slot, rect, this.width, this.height, (src, at, size) => encoder.copyTextureToTexture(src, { texture: dst, origin: { x: at.x, y: at.y } }, size))
  }

  uploadMask(id: string, rect: Rect, bytes: Uint8Array): void {
    const slot = this.slotOf(id)
    this.#masks.write(slot, rect, bytes, rect.w, this.width, this.height)
    this.#downsampleNow('mask', slot, rect)
    this.markDirty(rect)
  }

  async #readAtlas(atlas: PageAtlas, slot: number | undefined, rect: Rect): Promise<Uint8Array> {
    const device = this.engine.device
    const bpp = atlas.bpp
    const bytesPerRow = Math.ceil((rect.w * bpp) / 256) * 256
    const buffer = device.createBuffer({ size: bytesPerRow * rect.h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
    const encoder = device.createCommandEncoder({ label: 'atlas readback' })
    const absent = slot === undefined ? [rect] : atlas.copyOut(slot, rect, this.width, this.height, (src, at, size) =>
      encoder.copyTextureToBuffer(src, { buffer, offset: at.y * bytesPerRow + at.x * bpp, bytesPerRow, rowsPerImage: size.height }, size))
    device.queue.submit([encoder.finish()])
    await buffer.mapAsync(GPUMapMode.READ)
    const mapped = new Uint8Array(buffer.getMappedRange())
    const out = new Uint8Array(rect.w * rect.h * bpp)
    for (let y = 0; y < rect.h; y++) out.set(mapped.subarray(y * bytesPerRow, y * bytesPerRow + rect.w * bpp), y * rect.w * bpp)
    buffer.unmap()
    buffer.destroy()
    if (atlas.fill !== 0) {
      for (const r of absent) {
        for (let y = r.y - rect.y; y < r.y - rect.y + r.h; y++) out.fill(atlas.fill, (y * rect.w + (r.x - rect.x)) * bpp, (y * rect.w + (r.x - rect.x) + r.w) * bpp)
      }
    }
    return out
  }

  readMask(id: string, rect: Rect): Promise<Uint8Array> {
    return this.#readAtlas(this.#masks, this.#slots.get(id), rect)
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
    this.#layers.dropSlot(slot)
    this.#masks.dropSlot(slot)
    this.#slots.delete(id)
    this.#free.push(slot)
  }

  #grow(capacity: number): void {
    this.#layers.growSlots(capacity)
    this.#masks.growSlots(capacity)
    this.#capacity = capacity
  }

  reserve(pages: number): void {
    this.#layers.reserve(pages)
  }

  upload(id: string, rect: Rect, rgba: Uint8Array): void {
    const slot = this.slotOf(id)
    this.#layers.write(slot, rect, rgba, rect.w * 4, this.width, this.height)
    this.#downsampleNow('pixels', slot, rect)
    this.markDirty(rect)
  }

  clearLayer(id: string): void {
    const slot = this.slotOf(id)
    this.#layers.dropSlot(slot)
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
    const b = rect && bytes ? clipRect(rect, this.width, this.height) : null
    this.#selBounds = b
    const w = b ? b.w : 1
    const h = b ? b.h : 1
    if (this.#selection.width !== w || this.#selection.height !== h) {
      this.#selection.destroy()
      this.#selection = this.#createSelection(w, h)
    }
    if (b && bytes) {
      this.engine.device.queue.writeTexture({ texture: this.#selection }, bytes as Uint8Array<ArrayBuffer>, { bytesPerRow: b.w, rowsPerImage: b.h }, { width: b.w, height: b.h })
    }
  }

  #selRect(): [number, number, number, number] {
    const b = this.#selBounds
    return b ? [b.x, b.y, b.w, b.h] : [0, 0, 0, 0]
  }

  #writeLut(adj: Adjustment | null): void {
    if (adj?.lut) this.engine.device.queue.writeBuffer(this.#lut, 0, new Float32Array(adj.lut))
  }

  setAdjust(id: string | null, adj: Adjustment | null): void {
    this.#writeLut(adj)
    this.#adjust = id && adj ? { id, adj } : null
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setFilter(id: string | null, params: FilterPreview | null): void {
    this.#filter = id && params ? { id, params } : null
    if (!this.#filter) this.#dropFilterTemps()
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  #dropFilterTemps(): void {
    this.#filterTemps?.a.destroy()
    this.#filterTemps?.b.destroy()
    this.#filterTemps = null
  }

  #temps(format: FilterFormat, w: number, h: number): { a: GPUTexture; b: GPUTexture } {
    const t = this.#filterTemps
    if (t && t.format === format && t.w === w && t.h === h) return t
    this.#dropFilterTemps()
    const usage = GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.TEXTURE_BINDING
    const make = (label: string) => this.engine.device.createTexture({ label, size: { width: w, height: h }, format, usage })
    const next = { format, w, h, a: make('filter a'), b: make('filter b') }
    this.#filterTemps = next
    return next
  }

  #encodeFilter(encoder: GPUCommandEncoder, region: { level: number; x: number; y: number; w: number; h: number }): boolean {
    const filter = this.#filter
    const slot = filter && filter.id === this.#activeId ? this.#slots.get(filter.id) : undefined
    if (!filter || slot === undefined) return false
    const device = this.engine.device
    const g = this.#layers.geometry
    const plan = filterPlan(filter.params.radius, region.level)
    const scale = 2 ** (plan.level - region.level)
    const cw = g.width[plan.level]!
    const ch = g.height[plan.level]!
    const pad = plan.taps + 1
    const sx = Math.max(0, Math.floor(region.x / scale) - pad)
    const sy = Math.max(0, Math.floor(region.y / scale) - pad)
    const ex = Math.min(cw, Math.ceil((region.x + region.w) / scale) + pad)
    const ey = Math.min(ch, Math.ceil((region.y + region.h) / scale) + pad)
    const src = { x: sx, y: sy, w: ex - sx, h: ey - sy }
    if (src.w <= 0 || src.h <= 0) return false
    if (this.#filterTex.width !== region.w || this.#filterTex.height !== region.h) {
      this.#filterTex.destroy()
      this.#filterTex = this.#createComposite(region.w, region.h)
    }
    this.#filterOrigin = [region.x, region.y]
    this.#filterExact = plan.level === 0 && region.level === 0
    const data = new ArrayBuffer(64)
    const i32 = new Int32Array(data)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    i32.set([src.x, src.y, src.w, src.h, region.x, region.y, region.w, region.h], 0)
    u.set([slot, plan.level, region.level, plan.taps, filter.params.kind === 'unsharp_mask' ? 1 : 0], 8)
    f.set([scale, filter.params.amount ?? 1, filter.params.threshold ?? 0], 13)
    device.queue.writeBuffer(this.#filterUniform, 0, data)
    const passes: Array<{ box: boolean; axis: number; left: number; right: number }> = plan.boxes
      ? [0, 1].flatMap((axis) => plan.boxes!.map(([left, right]) => ({ box: true, axis, left, right })))
      : [0, 1].map((axis) => ({ box: false, axis, left: 0, right: 0 }))
    const passData = new Int32Array((PASS_STRIDE / 4) * passes.length)
    passes.forEach((p, i) => passData.set([p.axis, p.left, p.right, 0], (i * PASS_STRIDE) / 4))
    device.queue.writeBuffer(this.#passUniform, 0, passData)
    const weights = device.createBuffer({ label: 'filter weights', size: plan.weights.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(weights, 0, plan.weights)
    this.#retired.push(weights)
    const format: FilterFormat = this.#filterExact ? 'rgba32float' : 'rgba16float'
    const temps = this.#temps(format, src.w, src.h)
    const pipes = this.engine.filterPipelines[format]
    const pages = [
      { binding: 0, resource: this.#layers.texture.createView({ dimension: '2d-array' }) },
      { binding: 1, resource: this.#layers.levelTexture.createView({ dimension: '2d-array' }) },
      { binding: 2, resource: { buffer: this.#layers.table } },
      { binding: 3, resource: { buffer: this.#levels } },
    ]
    const uniformEntry = { binding: 4, resource: { buffer: this.#filterUniform } }
    const run = (pipeline: GPUComputePipeline, entries: GPUBindGroupEntry[], w: number, h: number) => {
      const pass = encoder.beginComputePass({ label: pipeline.label })
      pass.setPipeline(pipeline)
      pass.setBindGroup(0, device.createBindGroup({ layout: pipeline.getBindGroupLayout(0), entries }))
      pass.dispatchWorkgroups(Math.ceil(w / 8), Math.ceil(h / 8))
      pass.end()
    }
    run(pipes.load, [...pages, uniformEntry, { binding: 7, resource: temps.a.createView() }], src.w, src.h)
    let from = temps.a
    let to = temps.b
    passes.forEach((p, i) => {
      const entries: GPUBindGroupEntry[] = [
        uniformEntry,
        { binding: 6, resource: from.createView() },
        { binding: 7, resource: to.createView() },
        { binding: 9, resource: { buffer: this.#passUniform, offset: i * PASS_STRIDE, size: 16 } },
      ]
      if (!p.box) entries.push({ binding: 5, resource: { buffer: weights } })
      run(p.box ? pipes.box : pipes.convolve, entries, src.w, src.h)
      ;[from, to] = [to, from]
    })
    const finish = [...pages, uniformEntry, { binding: 6, resource: from.createView() }, { binding: 8, resource: this.#filterTex.createView() }]
    run(pipes.finish, finish, region.w, region.h)
    perf.span('gpu', 'filter', 0, { level: plan.level, taps: plan.taps, boxes: plan.boxes ? 3 : 0, w: src.w, h: src.h, format })
    return true
  }

  async readFilterPreview(): Promise<{ rect: Rect; rgba: Uint8Array } | null> {
    if (!this.#filterOn || !this.#filterExact) return null
    const [ox, oy] = this.#filterOrigin
    const rect = intersect(this.#visible, { x: ox, y: oy, w: this.#filterTex.width, h: this.#filterTex.height })
    if (rect.w <= 0 || rect.h <= 0) return null
    const rgba = await this.#readTexture(this.#filterTex, { x: rect.x - ox, y: rect.y - oy, w: rect.w, h: rect.h })
    return { rect, rgba }
  }

  async #readTexture(texture: GPUTexture, rect: Rect): Promise<Uint8Array> {
    const device = this.engine.device
    const bytesPerRow = Math.ceil((rect.w * 4) / 256) * 256
    const buffer = device.createBuffer({ size: bytesPerRow * rect.h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
    const encoder = device.createCommandEncoder({ label: 'texture readback' })
    encoder.copyTextureToBuffer({ texture, origin: { x: rect.x, y: rect.y } }, { buffer, bytesPerRow, rowsPerImage: rect.h }, { width: rect.w, height: rect.h })
    this.#submit(encoder)
    await buffer.mapAsync(GPUMapMode.READ)
    const mapped = new Uint8Array(buffer.getMappedRange())
    const out = new Uint8Array(rect.w * rect.h * 4)
    for (let y = 0; y < rect.h; y++) out.set(mapped.subarray(y * bytesPerRow, y * bytesPerRow + rect.w * 4), y * rect.w * 4)
    buffer.unmap()
    buffer.destroy()
    return out
  }

  bakeAdjust(id: string, rect: Rect, adj: Adjustment): void {
    const slot = this.#slots.get(id)
    let r = clipRect(rect, this.width, this.height)
    if (r && this.#selBounds) r = clipRect(intersect(r, this.#selBounds), this.width, this.height)
    if (slot === undefined || !r) return
    const device = this.engine.device
    this.#writeLut(adj)
    this.#layers.sync()
    const scratch = this.#scratch(r, 'rgba8unorm')
    const encoder = device.createCommandEncoder({ label: 'adjust' })
    this.#copyRegion(encoder, this.#layers, slot, r, scratch)
    const u = adjustUniform(adj)
    const data = new ArrayBuffer(96)
    const ui = new Uint32Array(data)
    const f = new Float32Array(data)
    const i32 = new Int32Array(data)
    ui.set([r.x, r.y, r.w, r.h, u.code, this.#selBounds ? 1 : 0, slot, 0, this.width, this.height, 0, 0], 0)
    f.set(u.a, 12)
    f.set(u.b, 16)
    i32.set(this.#selRect(), 20)
    const uniform = device.createBuffer({ label: 'adjust', size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(uniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'adjust' })
    pass.setPipeline(this.engine.adjustPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.adjustPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: scratch.createView() },
          { binding: 1, resource: this.#layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 2, resource: { buffer: uniform } },
          { binding: 3, resource: this.#selection.createView() },
          { binding: 4, resource: { buffer: this.#layers.table } },
          { binding: 5, resource: { buffer: this.#levels } },
          { binding: 7, resource: { buffer: this.#lut } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(r.w / 8), Math.ceil(r.h / 8))
    pass.end()
    this.#downsample(encoder, 'pixels', slot, r)
    this.#submit(encoder)
    uniform.destroy()
    scratch.destroy()
    this.markDirty(r)
  }

  markDirty(rect: Rect): void {
    const clipped = clipRect(rect, this.width, this.height)
    if (clipped) this.#dirty = union(this.#dirty, clipped)
  }

  get stroking(): boolean {
    return this.#strokeStyle !== null
  }

  beginStroke(style: StrokeStyle): void {
    this.#pendingBake?.run()
    this.#pendingBake = null
    this.#strokeStyle = style
    this.#strokeRect = null
    this.#pending = { dabs: [], rect: null }
  }

  addDabs(dabs: readonly number[]): void {
    const stroke = this.#strokeStyle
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

  #retired: GPUBuffer[] = []

  #ensureStroke(encoder: GPUCommandEncoder, rect: Rect): void {
    const tilesX = this.#layers.geometry.tilesX[0]!
    const need = tilesOf(rect, this.width, this.height).filter((t) => this.#strokeCpu[t.ty * tilesX + t.tx] === 0)
    if (need.length === 0) return
    const total = this.#strokePages + need.length
    if (total * STROKE_PAGE_BYTES > this.#stroke.size) {
      const next = this.#createStroke(Math.max(total, (this.#stroke.size / STROKE_PAGE_BYTES) * 2))
      encoder.copyBufferToBuffer(this.#stroke, 0, next, 0, this.#strokePages * STROKE_PAGE_BYTES)
      this.#retired.push(this.#stroke)
      this.#stroke = next
    }
    for (const t of need) {
      const page = this.#strokePages++
      this.#strokeCpu[t.ty * tilesX + t.tx] = page + 1
      encoder.clearBuffer(this.#stroke, page * STROKE_PAGE_BYTES, STROKE_PAGE_BYTES)
    }
    this.#strokeDirty = true
  }

  #resetStroke(): void {
    this.#strokeCpu.fill(0)
    this.#strokePages = 0
    this.#strokeDirty = true
  }

  #sync(): void {
    this.#layers.sync()
    this.#masks.sync()
    if (this.#strokeDirty) {
      this.engine.device.queue.writeBuffer(this.#strokeTable, 0, this.#strokeCpu)
      this.#strokeDirty = false
    }
  }

  #submit(encoder: GPUCommandEncoder): void {
    this.#sync()
    this.engine.device.queue.submit([encoder.finish()])
    for (const b of this.#retired) b.destroy()
    this.#retired = []
  }

  #pendingBake: { done: boolean; rect: Rect | null; run: () => Rect | null } | null = null

  async endStroke(): Promise<Rect | null> {
    const stroke = this.#strokeStyle
    if (!stroke) return null
    const flush = this.engine.device.createCommandEncoder({ label: 'stroke flush' })
    this.#encodeStamps(flush)
    this.#submit(flush)
    const rect = this.#strokeRect
    const id = this.#activeId
    const job = {
      done: false,
      rect: null as Rect | null,
      run: (): Rect | null => {
        if (!job.done) {
          job.done = true
          job.rect = this.#bakeStroke(stroke, rect, id)
        }
        return job.rect
      },
    }
    this.#pendingBake = job
    if (rect && id) await this.#resident(stroke.target === 'mask' ? 'mask' : 'pixels', id, rect)
    const out = job.run()
    if (this.#pendingBake === job) this.#pendingBake = null
    return out
  }

  #bakeStroke(stroke: StrokeStyle, rect: Rect | null, id: string | null): Rect | null {
    const device = this.engine.device
    const encoder = device.createCommandEncoder({ label: 'end stroke' })
    const slot = id ? this.#slots.get(id) : undefined
    const scratches: GPUTexture[] = []
    const uniforms: GPUBuffer[] = []
    if (rect && slot !== undefined && stroke.target === 'mask') {
      this.#masks.ensure(slot, rect, this.width, this.height)
      const scratch = this.#scratch(rect, 'r8unorm')
      scratches.push(scratch)
      this.#copyRegion(encoder, this.#masks, slot, rect, scratch)
      const tiles = tilesOf(rect, this.width, this.height)
      const uniform = device.createBuffer({ label: 'mask bake', size: tiles.length * 256, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
      uniforms.push(uniform)
      const data = new ArrayBuffer(tiles.length * 256)
      const sel = this.#selRect()
      tiles.forEach((t, i) => {
        const c = cellOf(this.#masks.page(slot, t.tx, t.ty) - 1)
        const base = (i * 256) / 4
        const i32 = new Int32Array(data)
        const u32 = new Uint32Array(data)
        const f32 = new Float32Array(data)
        i32.set([rect.x, rect.y], base)
        u32.set([this.width, this.#selBounds ? 1 : 0], base + 2)
        f32.set([stroke.opacity, grayOf(stroke.color)], base + 4)
        i32.set(sel, base + 8)
        i32.set([c.x, c.y, t.tx * TILE, t.ty * TILE], base + 12)
      })
      device.queue.writeBuffer(uniform, 0, data)
      const bySheet = new Map<number, number[]>()
      tiles.forEach((t, i) => {
        const sheet = cellOf(this.#masks.page(slot, t.tx, t.ty) - 1).sheet
        bySheet.set(sheet, [...(bySheet.get(sheet) ?? []), i])
      })
      for (const [sheet, indices] of bySheet) {
        const pass = encoder.beginRenderPass({
          label: 'mask bake',
          colorAttachments: [{ view: this.#masks.texture.createView({ dimension: '2d', baseArrayLayer: sheet, arrayLayerCount: 1 }), loadOp: 'load', storeOp: 'store' }],
        })
        pass.setPipeline(this.engine.maskBakePipeline)
        for (const i of indices) {
          const t = tiles[i]!
          const c = cellOf(this.#masks.page(slot, t.tx, t.ty) - 1)
          pass.setBindGroup(
            0,
            device.createBindGroup({
              layout: this.engine.maskBakePipeline.getBindGroupLayout(0),
              entries: [
                { binding: 0, resource: scratch.createView() },
                { binding: 1, resource: { buffer: this.#stroke } },
                { binding: 2, resource: { buffer: uniform, offset: i * 256, size: 64 } },
                { binding: 3, resource: this.#selection.createView() },
                { binding: 4, resource: { buffer: this.#strokeTable } },
              ],
            }),
          )
          pass.setScissorRect(c.x + (t.rect.x - t.tx * TILE), c.y + (t.rect.y - t.ty * TILE), t.rect.w, t.rect.h)
          pass.draw(3)
        }
        pass.end()
      }
      this.#downsample(encoder, 'mask', slot, rect)
      this.markDirty(rect)
    } else if (rect && slot !== undefined) {
      this.#layers.ensure(slot, rect, this.width, this.height)
      const scratch = this.#scratch(rect, 'rgba8unorm')
      scratches.push(scratch)
      this.#copyRegion(encoder, this.#layers, slot, rect, scratch)
      const data = new ArrayBuffer(80)
      const u = new Uint32Array(data)
      const f = new Float32Array(data)
      const i32 = new Int32Array(data)
      u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, stroke.tool === 'eraser' ? 2 : 1], 0)
      f[7] = stroke.opacity
      f.set([stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1], 8)
      u.set([this.#selBounds ? 1 : 0, slot], 12)
      i32.set(this.#selRect(), 16)
      device.queue.writeBuffer(this.#bakeUniform, 0, data)
      const pass = encoder.beginComputePass({ label: 'bake' })
      pass.setPipeline(this.engine.bakePipeline)
      pass.setBindGroup(
        0,
        device.createBindGroup({
          layout: this.engine.bakePipeline.getBindGroupLayout(0),
          entries: [
            { binding: 0, resource: scratch.createView() },
            { binding: 1, resource: { buffer: this.#stroke } },
            { binding: 2, resource: this.#layers.texture.createView({ dimension: '2d-array' }) },
            { binding: 3, resource: { buffer: this.#bakeUniform } },
            { binding: 4, resource: this.#selection.createView() },
            { binding: 5, resource: { buffer: this.#layers.table } },
            { binding: 6, resource: { buffer: this.#strokeTable } },
            { binding: 7, resource: { buffer: this.#levels } },
          ],
        }),
      )
      pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
      pass.end()
      this.#downsample(encoder, 'pixels', slot, rect)
      this.markDirty(rect)
    }
    this.#submit(encoder)
    for (const t of scratches) t.destroy()
    for (const b of uniforms) b.destroy()
    this.#resetStroke()
    this.#strokeStyle = null
    this.#strokeRect = null
    return rect
  }

  #encodeStamps(encoder: GPUCommandEncoder): void {
    const stroke = this.#strokeStyle
    const pending = this.#pending
    if (!stroke || pending.dabs.length === 0 || !pending.rect) {
      this.#pending = { dabs: [], rect: null }
      return
    }
    const device = this.engine.device
    const rect = pending.rect
    this.#ensureStroke(encoder, rect)
    const count = pending.dabs.length / 2
    const bytes = pending.dabs.length * 4
    if (this.#dabBuffer.size < bytes) {
      this.#retired.push(this.#dabBuffer)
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
          { binding: 0, resource: { buffer: this.#stroke } },
          { binding: 1, resource: { buffer: this.#dabBuffer, size: bytes } },
          { binding: 2, resource: { buffer: this.#stampUniform } },
          { binding: 3, resource: { buffer: this.#strokeTable } },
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
    const region = this.#region
    if (!dirty || !region) return
    this.#dirty = null
    const wasOn = this.#filterOn
    this.#filterOn = this.#encodeFilter(encoder, region)
    if (this.#filterOn || wasOn) {
      this.#compositePass(encoder, this.#composite, this.#compositeUniform, region, region, region.level)
      return
    }
    const n = 2 ** region.level
    const x0 = Math.max(region.x, Math.floor(dirty.x / n))
    const y0 = Math.max(region.y, Math.floor(dirty.y / n))
    const x1 = Math.min(region.x + region.w, Math.ceil((dirty.x + dirty.w) / n))
    const y1 = Math.min(region.y + region.h, Math.ceil((dirty.y + dirty.h) / n))
    if (x1 <= x0 || y1 <= y0) return
    this.#compositePass(encoder, this.#composite, this.#compositeUniform, { x: x0, y: y0, w: x1 - x0, h: y1 - y0 }, region, region.level)
  }

  #compositePass(encoder: GPUCommandEncoder, target: GPUTexture, uniform: GPUBuffer, dirty: Rect, origin: { x: number; y: number }, level: number): void {
    const device = this.engine.device
    const count = this.#order.length
    const metaBytes = Math.max(1, count) * META_STRIDE
    if (this.#metaBuffer.size < metaBytes) {
      this.#retired.push(this.#metaBuffer)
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
    const stroke = this.#strokeStyle
    const data = new ArrayBuffer(192)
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
    i32.set(this.#selRect(), 40)
    i32.set([origin.x, origin.y], 44)
    u[46] = level
    if (this.#filterOn && target === this.#composite) {
      u[47] = 1
      i32.set(this.#filterOrigin, 34)
    }
    device.queue.writeBuffer(uniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'composite' })
    pass.setPipeline(this.engine.compositePipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.compositePipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: this.#layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 1, resource: { buffer: this.#metaBuffer } },
          { binding: 2, resource: { buffer: this.#stroke } },
          { binding: 3, resource: target.createView() },
          { binding: 4, resource: { buffer: uniform } },
          { binding: 5, resource: this.#selection.createView() },
          { binding: 6, resource: this.#masks.texture.createView({ dimension: '2d-array' }) },
          { binding: 7, resource: { buffer: this.#lut } },
          { binding: 8, resource: { buffer: this.#layers.table } },
          { binding: 9, resource: { buffer: this.#masks.table } },
          { binding: 10, resource: { buffer: this.#strokeTable } },
          { binding: 12, resource: this.#layers.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 13, resource: this.#masks.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 14, resource: { buffer: this.#levels } },
          { binding: 15, resource: this.#filterTex.createView() },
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
    this.#updateRegion(view, canvas.width, canvas.height)
    this.#residency()
    this.#encodeComposite(encoder)
    const data = new ArrayBuffer(160)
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
    const region = this.#region
    if (region) f.set([region.x, region.y, region.w, region.h, 2 ** region.level], 32)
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
    const probe = this.#encodeProbe(encoder)
    this.#submit(encoder)
    perf.sample('gpu:encode', performance.now() - t0)
    if (probe) void this.#logProbe(probe)
  }

  #probeFrame = 0

  #encodeProbe(encoder: GPUCommandEncoder): { buffer: GPUBuffer; frame: number; filter: boolean } | null {
    const at = this.engine.probe
    const region = this.#region
    if (!at || !region) return null
    const n = 2 ** region.level
    const x = Math.floor(at.x / n) - region.x
    const y = Math.floor(at.y / n) - region.y
    if (x < 0 || y < 0 || x >= this.#composite.width || y >= this.#composite.height) return null
    const buffer = this.engine.device.createBuffer({ label: 'probe', size: 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
    encoder.copyTextureToBuffer({ texture: this.#composite, origin: { x, y } }, { buffer, bytesPerRow: 256 }, { width: 1, height: 1 })
    return { buffer, frame: ++this.#probeFrame, filter: this.#filterOn }
  }

  async #logProbe(probe: { buffer: GPUBuffer; frame: number; filter: boolean }): Promise<void> {
    await probe.buffer.mapAsync(GPUMapMode.READ)
    const rgba = [...new Uint8Array(probe.buffer.getMappedRange(), 0, 4)]
    probe.buffer.unmap()
    probe.buffer.destroy()
    console.log(`[probe] ${JSON.stringify({ frame: probe.frame, t: Math.round(performance.now()), rgba, filter: probe.filter })}`)
  }

  async readPixels(source: 'composite' | { layer: string }, rect: Rect): Promise<Uint8Array> {
    if (source !== 'composite') return this.#readAtlas(this.#layers, this.#slots.get(source.layer), rect)
    const device = this.engine.device
    const target = this.#createComposite(rect.w, rect.h)
    const uniform = device.createBuffer({ label: 'composite readback', size: 192, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    const encoder = device.createCommandEncoder({ label: 'readback' })
    this.#compositePass(encoder, target, uniform, rect, rect, 0)
    this.#submit(encoder)
    const out = await this.#readTexture(target, { x: 0, y: 0, w: rect.w, h: rect.h })
    target.destroy()
    uniform.destroy()
    return out
  }
}

export function intersect(a: Rect, b: Rect): Rect {
  const x = Math.max(a.x, b.x)
  const y = Math.max(a.y, b.y)
  return { x, y, w: Math.max(0, Math.min(a.x + a.w, b.x + b.w) - x), h: Math.max(0, Math.min(a.y + a.h, b.y + b.h) - y) }
}

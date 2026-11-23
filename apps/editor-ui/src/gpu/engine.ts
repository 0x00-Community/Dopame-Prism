import { perf } from '../core/perf.ts'
import type { DisplayBackend, FloatMove, LayerDisplayMeta, PageKind, PageLoader, ViewState } from '../core/display.ts'
import type { Adjustment, FilterPreview, Rect, StrokeStyle } from '../core/types.ts'
import { cellOf, LEVELS, levelRect, PageAtlas, TILE, tilesOf } from './atlas.ts'
import { ADJUST_CODES, COMPOSITE_PARAMS } from './layout.ts'
import { adjustTable } from '../core/adjustments.ts'
import { createFilterPipelines, FilterPass, filterPlan, kindPlan, type FilterPipelines } from './filter.ts'
import { ADJUST, BAKE, COMPOSITE, DISPLAY, DOWNSAMPLE, MASK_BAKE, SMUDGE, STAMP } from './shaders.ts'

export interface GpuInfo {
  readonly adapter: string
  readonly features: readonly string[]
  readonly maxTexture: number
  readonly maxStorageBinding: number
  readonly maxBuffer: number
}

export function grayOf(c: readonly [number, number, number]): number {
  return Math.fround((299 * c[0] + 587 * c[1] + 114 * c[2]) / 255000)
}

// `lutBase`: where a curves adjustment's table starts in the LUT buffer (b.x).
// Stroke modes in the shaders' applyStroke: 1 paint, 2 erase, 3 paint keeping alpha.
function strokeCode(stroke: StrokeStyle): number {
  // Smudge writes the layer itself as it goes (#encodeSmudge); nothing to overlay.
  if (stroke.tool === 'smudge') return 0
  if (stroke.tool === 'eraser') return 2
  if (stroke.tool === 'clone') return 4
  const tone = { dodge: 5, burn: 6, saturate: 7, desaturate: 8, blur: 9, sharpen: 10 } as const
  if (stroke.tool in tone) return tone[stroke.tool as keyof typeof tone]
  return stroke.lockAlpha ? 3 : 1
}

// The stroke's colour uniform; the tone tools carry their range in .r instead.
function strokeColor(stroke: StrokeStyle): number[] {
  if (stroke.toneRange !== undefined) return [stroke.toneRange, 0, 0, 1]
  return [stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1]
}

function adjustUniform(adj: Adjustment, lutBase = 0): { code: number; a: number[]; b: number[] } {
  const p = adj.params
  if (adj.kind === 'threshold') return { code: ADJUST_CODES.threshold, a: [p.level ?? 128, 0, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'levels') {
    const a = [(p.in_black ?? 0) / 255, (p.in_white ?? 255) / 255, p.gamma ?? 1, (p.out_black ?? 0) / 255]
    return { code: ADJUST_CODES.levels, a, b: [(p.out_white ?? 255) / 255, 0, 0, 0] }
  }
  if (adj.kind === 'brightness_contrast') {
    const contrast = p.contrast ?? 0
    const k = contrast >= 0 ? 1 / (1 - contrast / 101) : 1 + contrast / 100
    return { code: ADJUST_CODES.brightness_contrast, a: [(p.brightness ?? 0) / 255, k, 0, 0], b: [0, 0, 0, 0] }
  }
  if (adj.kind === 'posterize') return { code: ADJUST_CODES.posterize, a: [p.levels ?? 4, 0, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'hue_saturation') {
    return { code: ADJUST_CODES.hue_saturation, a: [p.hue ?? 0, (p.saturation ?? 0) / 100, (p.lightness ?? 0) / 100, 0], b: [0, 0, 0, 0] }
  }
  if (adj.kind === 'exposure') return { code: ADJUST_CODES.exposure, a: [p.exposure ?? 0, p.offset ?? 0, p.gamma ?? 1, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'vibrance') return { code: ADJUST_CODES.vibrance, a: [(p.vibrance ?? 0) / 100, (p.saturation ?? 0) / 100, 0, 0], b: [0, 0, 0, 0] }
  if (adj.kind === 'color_balance') return { code: ADJUST_CODES.color_balance, a: [p.preserve ?? 1, 0, 0, 0], b: [lutBase, 0, 0, 0] }
  if (adj.kind === 'black_white') {
    const w = (k: string, d: number) => (p[k] ?? d) / 100
    return { code: ADJUST_CODES.black_white, a: [w('reds', 40), w('yellows', 60), w('greens', 40), w('cyans', 60)], b: [w('blues', 20), w('magentas', 80), 0, 0] }
  }
  if (adj.kind === 'gradient_map') {
    const c = (k: string, d: number) => (p[k] ?? d) / 255
    return { code: ADJUST_CODES.gradient_map, a: [c('from_r', 0), c('from_g', 0), c('from_b', 0), 0], b: [c('to_r', 255), c('to_g', 255), c('to_b', 255), 0] }
  }
  if (adj.kind === 'photo_filter') {
    const c = (k: string, d: number) => (p[k] ?? d) / 255
    return { code: ADJUST_CODES.photo_filter, a: [c('filter_r', 236), c('filter_g', 138), c('filter_b', 0), (p.density ?? 25) / 100], b: [0, p.preserve ?? 1, 0, 0] }
  }
  // Channel Mixer: its 12 weights are in the LUT buffer (adjustTable).
  if (adj.kind === 'replace_color') {
    return { code: ADJUST_CODES.replace_color, a: [p.color_r ?? 0, p.color_g ?? 0, p.color_b ?? 0, p.fuzziness ?? 40], b: [p.hue ?? 0, (p.saturation ?? 0) / 100, (p.lightness ?? 0) / 100, 0] }
  }
  // Selective Color: its 36 changes are in the LUT buffer; a.x is Relative.
  if (adj.kind === 'selective_color') return { code: ADJUST_CODES.selective_color, a: [p.relative ?? 1, 0, 0, 0], b: [lutBase, 0, 0, 0] }
  if (adj.kind === 'channel_mixer') return { code: ADJUST_CODES.channel_mixer, a: [p.monochrome ?? 0, 0, 0, 0], b: [lutBase, 0, 0, 0] }
  return { code: ADJUST_CODES[adj.kind], a: [0, 0, 0, 0], b: [lutBase, 0, 0, 0] }
}

const META_STRIDE = 192
// The adjustment table buffer: the dialog preview's table first (Color Balance needs
// 3 x 256), then one block per adjustment layer that uses a table.
const PREVIEW_LUT = 3 * 256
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

export class GpuEngine {
  readonly device: GPUDevice
  readonly format: GPUTextureFormat
  readonly info: GpuInfo
  readonly stampPipeline: GPUComputePipeline
  readonly compositePipeline: GPUComputePipeline
  readonly bakePipeline: GPUComputePipeline
  readonly smudgePipeline: GPUComputePipeline
  readonly adjustPipeline: GPUComputePipeline
  readonly downsamplePipeline: GPUComputePipeline
  readonly filterPipelines: FilterPipelines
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
    this.smudgePipeline = compute(SMUDGE, 'smudge')
    this.adjustPipeline = compute(ADJUST, 'adjust')
    this.downsamplePipeline = compute(DOWNSAMPLE, 'downsample')
    this.filterPipelines = createFilterPipelines(device)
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

export interface GpuBudget {
  readonly basePages: number
  readonly levelPages: number
}

export const DEFAULT_BUDGET: GpuBudget = { basePages: 3072, levelPages: 1024 }

interface PendingStamp {
  dabs: number[]
  rect: Rect | null
}

export class DocGpu implements DisplayBackend {
  readonly kind = 'gpu' as const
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
  #lut: GPUBuffer
  // Curves adjustment layers: id → first entry of the layer's 256-entry block in #lut
  // (block 0 is the destructive preview's).
  #layerLuts = new Map<string, number>()
  #selection: GPUTexture
  #selBounds: Rect | null = null
  #metaBuffer: GPUBuffer
  #dabBuffer: GPUBuffer
  readonly #stampUniform: GPUBuffer
  readonly #compositeUniform: GPUBuffer
  readonly #bakeUniform: GPUBuffer
  readonly #viewUniform: GPUBuffer
  #order: LayerDisplayMeta[] = []
  #activeId: string | null = null
  #transforms = new Map<string, { inverse: readonly number[]; smooth: boolean }>()
  #strokeStyle: StrokeStyle | null = null
  #adjust: { id: string; adj: Adjustment } | null = null
  readonly #filter: FilterPass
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
    this.#filter = new FilterPass(device, engine.filterPipelines)
    this.#selection = this.#createSelection(1, 1)
    this.#lut = device.createBuffer({ label: 'adjust lut', size: PREVIEW_LUT * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC })
    this.#stroke = this.#createStroke(STROKE_PAGES_INITIAL)
    this.#strokeCpu = new Uint32Array(this.#layers.geometry.tilesX[0]! * this.#layers.geometry.tilesY[0]!)
    this.#strokeTable = device.createBuffer({ label: 'stroke page table', size: Math.max(4, this.#strokeCpu.byteLength), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#metaBuffer = device.createBuffer({ label: 'metas', size: META_STRIDE * 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dabBuffer = device.createBuffer({ label: 'dabs', size: 8 * 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    const uniform = (label: string, size: number) => device.createBuffer({ label, size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#stampUniform = uniform('stamp', 80)
    this.#compositeUniform = uniform('composite', COMPOSITE_PARAMS.size)
    this.#bakeUniform = uniform('bake', 80)
    this.#viewUniform = uniform('view', 192)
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
    // History Brush: keep its source (not in the layer order) loaded where it shows.
    const cloneId = this.#strokeStyle?.cloneId
    if (cloneId) for (const t of this.#layers.touch(this.slotOf(cloneId), region.level, rect)) void this.#request(cloneId, 'pixels', region.level, t.tx, t.ty)
    for (const meta of this.#order) {
      const op = meta.op ?? 'layer'
      if (!meta.visible || (op !== 'layer' && op !== 'adjust' && op !== 'quickmask' && !(op === 'end' && meta.mask))) continue
      const slot = this.#slots.get(meta.id)
      if (slot === undefined) continue
      const transformed = this.#transforms.has(meta.id)
      const want = transformed ? { x: 0, y: 0, w: this.#layers.geometry.width[region.level]!, h: this.#layers.geometry.height[region.level]! } : rect
      if (op === 'layer') {
        for (const t of this.#layers.touch(slot, region.level, want)) void this.#request(meta.id, 'pixels', region.level, t.tx, t.ty)
        this.#layers.touch(slot, LEVELS - 1, levelRect(this.#toBase(want, region.level), LEVELS - 1))
      }
      const filter = this.#filter.target
      if (op === 'layer' && filter?.id === meta.id) {
        const plan = kindPlan(filter.params, region.level) ?? filterPlan(filter.params.radius, region.level)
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
    const levels: Array<{ level: number; r: Rect }> = []
    for (let level = 1; level < LEVELS; level++) {
      const r = levelRect(rect, level)
      if (atlas.claimLevel(slot, level, r).length > 0) levels.push({ level, r })
    }
    for (const { level, r } of levels) {
      const data = new ArrayBuffer(48)
      const u = new Uint32Array(data)
      const f = new Float32Array(data)
      u.set([r.x, r.y, r.w, r.h, this.width, this.height, slot, level, kind === 'mask' ? 1 : 0], 0)
      f[9] = kind === 'mask' ? atlas.fillOf(slot) / 255 : 0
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
    this.#filter.destroy()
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

  uploadMask(id: string, rect: Rect, bytes: Uint8Array, value: number): void {
    const slot = this.slotOf(id)
    if (this.#masks.setSlotFill(slot, value)) this.#masks.markMissing(slot, { x: 0, y: 0, w: this.width, h: this.height }, null)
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
    const fill = slot === undefined ? atlas.fill : atlas.fillOf(slot)
    if (fill !== 0) {
      for (const r of absent) {
        for (let y = r.y - rect.y; y < r.y - rect.y + r.h; y++) out.fill(fill, (y * rect.w + (r.x - rect.x)) * bpp, (y * rect.w + (r.x - rect.x) + r.w) * bpp)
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

  setLayers(order: readonly LayerDisplayMeta[], activeId: string | null): void {
    const changed =
      order.length !== this.#order.length ||
      order.some((m, i) => {
        const o = this.#order[i]
        return (
          !o ||
          o.id !== m.id ||
          o.visible !== m.visible ||
          o.opacity !== m.opacity ||
          o.mode !== m.mode ||
          o.mask !== m.mask ||
          o.op !== m.op ||
          o.isolated !== m.isolated ||
          JSON.stringify(o.adjust) !== JSON.stringify(m.adjust) ||
          JSON.stringify(o.overlay) !== JSON.stringify(m.overlay)
        )
      })
    this.#order = [...order]
    this.#activeId = activeId
    for (const meta of order) if ((meta.op ?? 'layer') === 'layer' || meta.op === 'adjust' || meta.op === 'quickmask' || (meta.op === 'end' && meta.mask)) this.slotOf(meta.id)
    if (changed) this.#writeLayerLuts()
    if (changed) this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  #writeLayerLuts(): void {
    const tables: Array<{ id: string; table: readonly number[] }> = []
    for (const m of this.#order) {
      const table = m.op === 'adjust' && m.adjust ? adjustTable(m.adjust) : null
      if (table) tables.push({ id: m.id, table })
    }
    this.#layerLuts.clear()
    if (tables.length === 0) return
    const bytes = (PREVIEW_LUT + tables.reduce((n, t) => n + t.table.length, 0)) * 4
    if (this.#lut.size < bytes) {
      const old = this.#lut
      this.#lut = this.engine.device.createBuffer({ label: 'adjust lut', size: bytes * 2, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC })
      const encoder = this.engine.device.createCommandEncoder({ label: 'lut grow' })
      encoder.copyBufferToBuffer(old, 0, this.#lut, 0, PREVIEW_LUT * 4)
      this.#submit(encoder)
      this.#retired.push(old)
    }
    let base = PREVIEW_LUT
    for (const { id, table } of tables) {
      this.#layerLuts.set(id, base)
      this.engine.device.queue.writeBuffer(this.#lut, base * 4, new Float32Array(table))
      base += table.length
    }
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
    const table = adj ? adjustTable(adj) : null
    if (table) this.engine.device.queue.writeBuffer(this.#lut, 0, new Float32Array(table))
  }

  setAdjust(id: string | null, adj: Adjustment | null): void {
    this.#writeLut(adj)
    this.#adjust = id && adj ? { id, adj } : null
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setFilter(id: string | null, params: FilterPreview | null): void {
    this.#filter.set(id, params)
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  async readFilterPreview(): Promise<{ rect: Rect; rgba: Uint8Array } | null> {
    const filter = this.#filter
    if (!filter.on || !filter.exact) return null
    const [ox, oy] = filter.origin
    const rect = intersect(this.#visible, { x: ox, y: oy, w: filter.texture.width, h: filter.texture.height })
    if (rect.w <= 0 || rect.h <= 0) return null
    const rgba = await this.#readTexture(filter.texture, { x: rect.x - ox, y: rect.y - oy, w: rect.w, h: rect.h })
    return { rect, rgba }
  }

  #filterSources(): { layers: PageAtlas; levels: GPUBuffer; slot: number } | null {
    const target = this.#filter.target
    const slot = target && target.id === this.#activeId ? this.#slots.get(target.id) : undefined
    return slot === undefined ? null : { layers: this.#layers, levels: this.#levels, slot }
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
    this.#smudge?.accum.destroy()
    this.#smudge = null
    if (style.tool === 'smudge') {
      const r = Math.max(style.size / 2, 0.5)
      const d = 2 * (Math.ceil(r) + 1) + 1
      this.#smudge = { accum: this.engine.device.createBuffer({ label: 'smudge accum', size: d * d * 16, usage: GPUBufferUsage.STORAGE }), d, started: false, wait: null }
    }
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
    for (const t of this.#retiredTextures) t.destroy()
    this.#retiredTextures = []
  }

  #pendingBake: { done: boolean; rect: Rect | null; run: () => Rect | null } | null = null

  async endStroke(): Promise<Rect | null> {
    const stroke = this.#strokeStyle
    if (!stroke) return null
    const flush = this.engine.device.createCommandEncoder({ label: 'stroke flush' })
    this.#encodeStamps(flush)
    this.#submit(flush)
    if (this.#smudge) {
      // Smudge is already in the layer (after any pages it still waits for); the
      // worker's result replaces it on commit.
      for (let guard = 0; guard < 64 && this.#smudge.wait && this.#pending.dabs.length > 0; guard++) {
        await this.#smudge.wait
        const more = this.engine.device.createCommandEncoder({ label: 'smudge flush' })
        this.#encodeStamps(more)
        this.#submit(more)
      }
      const done = this.#strokeRect
      this.#smudge.accum.destroy()
      this.#smudge = null
      this.#resetStroke()
      this.#strokeStyle = null
      this.#strokeRect = null
      return done
    }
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
    const source = rect && id ? (focusHalo(stroke, rect, this.width, this.height) ?? (stroke.cloneOffset ? cloneSourceRect(rect, stroke.cloneOffset, this.width, this.height) : null)) : null
    if (source && id) await this.#resident('pixels', stroke.cloneId ?? id, source)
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
      // Clone Stamp: the layer at the source offset, aligned with `scratch`.
      let clone = scratch
      let color = strokeColor(stroke)
      const halo = focusHalo(stroke, rect, this.width, this.height)
      if (halo) {
        // Blur / Sharpen read 2 px around the rect.
        this.#layers.ensure(slot, halo, this.width, this.height)
        clone = this.#scratch(halo, 'rgba8unorm')
        scratches.push(clone)
        this.#copyRegion(encoder, this.#layers, slot, halo, clone)
        color = [rect.x - halo.x, rect.y - halo.y, halo.w, halo.h]
      } else if (stroke.cloneOffset) {
        clone = this.#scratch(rect, 'rgba8unorm')
        scratches.push(clone)
        const [dx, dy] = stroke.cloneOffset
        const from = stroke.cloneId ? this.slotOf(stroke.cloneId) : slot
        this.#copyRegion(encoder, this.#layers, from, { x: rect.x - dx, y: rect.y - dy, w: rect.w, h: rect.h }, clone)
      }
      const data = new ArrayBuffer(80)
      const u = new Uint32Array(data)
      const f = new Float32Array(data)
      const i32 = new Int32Array(data)
      u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, strokeCode(stroke)], 0)
      f[7] = stroke.opacity
      f.set(color, 8)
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
            { binding: 8, resource: clone.createView() },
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

  #smudge: { accum: GPUBuffer; d: number; started: boolean; wait: Promise<void> | null } | null = null
  #retiredTextures: GPUTexture[] = []

  // Smudge (protocol §5): the pending dabs in order, each a copy of its box and one
  // dispatch writing the layer atlas, with the same box geometry as the worker.
  #encodeSmudge(encoder: GPUCommandEncoder, stroke: StrokeStyle, smudge: { accum: GPUBuffer; d: number; started: boolean; wait: Promise<void> | null }): void {
    const pending = this.#pending
    this.#pending = { dabs: [], rect: null }
    const slot = this.#activeId ? this.#slots.get(this.#activeId) : undefined
    if (slot === undefined || pending.dabs.length === 0) return
    const device = this.engine.device
    const r = Math.max(stroke.size / 2, 0.5)
    const inner = Math.min(stroke.hardness, Math.max(0, 1 - 1 / r))
    const R = Math.ceil(r) + 1
    let region: Rect = { x: 0, y: 0, w: this.width, h: this.height }
    if (stroke.clip) region = intersect(region, { x: Math.floor(stroke.clip.x), y: Math.floor(stroke.clip.y), w: Math.ceil(stroke.clip.x + stroke.clip.w) - Math.floor(stroke.clip.x), h: Math.ceil(stroke.clip.y + stroke.clip.h) - Math.floor(stroke.clip.y) })
    if (this.#selBounds) region = intersect(region, this.#selBounds)
    const count = pending.dabs.length / 2
    const uniform = device.createBuffer({ label: 'smudge uniforms', size: (count + 1) * 256, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#retired.push(uniform)
    const data = new ArrayBuffer((count + 1) * 256)
    const sel = this.#selRect()
    const write = (k: number, box: Rect, ox: number, oy: number, mode: number, cx: number, cy: number) => {
      const i32 = new Int32Array(data, k * 256, 28)
      const u32 = new Uint32Array(data, k * 256, 28)
      const f32 = new Float32Array(data, k * 256, 28)
      i32.set([box.x, box.y, box.w, box.h, ox, oy], 0)
      u32.set([smudge.d, mode], 6)
      f32.set([cx, cy, r, inner, stroke.flow, stroke.opacity], 8)
      u32.set([this.#selBounds ? 1 : 0, slot], 14)
      f32.set([stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1], 16)
      i32.set(sel, 20)
      u32[24] = stroke.finger ? 1 : 0
    }
    let rect: Rect | null = null
    let k = 0
    for (let i = 0; i < count; i++) {
      const cx = pending.dabs[i * 2]!
      const cy = pending.dabs[i * 2 + 1]!
      const ox = Math.floor(cx) - R
      const oy = Math.floor(cy) - R
      const box = intersect({ x: ox, y: oy, w: smudge.d, h: smudge.d }, region)
      const empty = box.w <= 0 || box.h <= 0
      if (empty && smudge.started) continue
      if (!empty && this.#layers.ensure(slot, box, this.width, this.height).length > 0) {
        // Full-resolution pages under the brush are not loaded (zoomed out): keep this
        // dab and the rest in order, load them, and carry on in a later frame.
        this.#pending = { dabs: pending.dabs.slice(i * 2), rect: pending.rect }
        if (!smudge.wait && this.#activeId) {
          let need = box
          for (let j = i + 1; j < count; j++) {
            const b = { x: Math.floor(pending.dabs[j * 2]!) - R, y: Math.floor(pending.dabs[j * 2 + 1]!) - R, w: smudge.d, h: smudge.d }
            const part = intersect(b, region)
            if (part.w > 0 && part.h > 0) need = union(need, part) ?? need
          }
          smudge.wait = this.#resident('pixels', this.#activeId, need).finally(() => {
            smudge.wait = null
            this.markDirty(need)
          })
        }
        break
      }
      const scratch = this.#scratch(empty ? { x: 0, y: 0, w: 1, h: 1 } : box, 'rgba8unorm')
      this.#retiredTextures.push(scratch)
      if (!empty) this.#copyRegion(encoder, this.#layers, slot, box, scratch)
      if (!smudge.started) {
        // The first dab loads the brush buffer (one extra uniform slot).
        write(k, empty ? { x: 0, y: 0, w: 0, h: 0 } : box, ox, oy, 0, cx, cy)
        this.#runSmudge(encoder, uniform, k++, scratch, Math.ceil(smudge.d / 8), Math.ceil(smudge.d / 8), smudge.accum)
        smudge.started = true
        if (empty) continue
      }
      write(k, box, ox, oy, 1, cx, cy)
      this.#runSmudge(encoder, uniform, k++, scratch, Math.ceil(box.w / 8), Math.ceil(box.h / 8), smudge.accum)
      rect = union(rect, box)
    }
    device.queue.writeBuffer(uniform, 0, data)
    if (!rect) return
    this.#downsample(encoder, 'pixels', slot, rect)
    this.#strokeRect = union(this.#strokeRect, rect)
    this.markDirty(rect)
  }

  #runSmudge(encoder: GPUCommandEncoder, uniform: GPUBuffer, k: number, scratch: GPUTexture, gx: number, gy: number, accum: GPUBuffer): void {
    const device = this.engine.device
    const pass = encoder.beginComputePass({ label: 'smudge' })
    pass.setPipeline(this.engine.smudgePipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.smudgePipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: scratch.createView() },
          { binding: 1, resource: { buffer: accum } },
          { binding: 2, resource: this.#layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 3, resource: { buffer: uniform, offset: k * 256, size: 112 } },
          { binding: 4, resource: this.#selection.createView() },
          { binding: 5, resource: { buffer: this.#layers.table } },
          { binding: 6, resource: { buffer: this.#levels } },
        ],
      }),
    )
    pass.dispatchWorkgroups(gx, gy)
    pass.end()
  }

  #encodeStamps(encoder: GPUCommandEncoder): void {
    const stroke = this.#strokeStyle
    if (stroke && this.#smudge) {
      this.#encodeSmudge(encoder, stroke, this.#smudge)
      return
    }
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
    const data = new ArrayBuffer(80)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i = new Int32Array(data)
    u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, count], 0)
    f[7] = r
    f[8] = inner
    f[9] = stroke.flow
    i.set([Math.floor(clip.x), Math.floor(clip.y), Math.ceil(clip.x + clip.w), Math.ceil(clip.y + clip.h)], 10)
    const roundness = stroke.roundness ?? 1
    const angle = ((stroke.angle ?? 0) * Math.PI) / 180
    f.set([Math.fround(Math.cos(Math.fround(angle))), Math.fround(Math.sin(Math.fround(angle))), 1 / roundness, roundness < 1 ? 0 : 1], 16)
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
    const wasOn = this.#filter.on
    const on = this.#filter.update(encoder, region, this.#filterSources(), (b) => this.#retired.push(b))
    if (on || wasOn) {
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
      const projective = !!transform && transform.inverse.length >= 9
      mu[base + 10] = transform?.smooth ? (projective && transform.inverse[8]! < 0 ? 3 : 1) : 0
      mf.set(projective ? [transform.inverse[6]!, transform.inverse[7]!] : [0, 0], base + 46)
      mu[base + 11] = meta.mask
      mf[base + 12] = meta.maskValue / 255
      mu[base + 13] = meta.op === 'begin' ? 1 : meta.op === 'end' ? 2 : meta.op === 'adjust' ? 3 : meta.op === 'quickmask' ? 4 : 0
      mu[base + 14] = meta.isolated ? 1 : meta.atop ? 2 : 0
      if (meta.op === 'adjust' && meta.adjust) {
        const au = adjustUniform(meta.adjust, this.#layerLuts.get(meta.id) ?? 0)
        mu[base + 15] = au.code
        mf.set(au.a, base + 16)
        mf.set(au.b, base + 20)
      }
      if (meta.overlay) {
        const c = meta.overlay.color
        mf.set([c[0] / 255, c[1] / 255, c[2] / 255, meta.overlay.opacity], base + 24)
        mu[base + 28] = meta.overlay.mode
        mu[base + 29] = 1
      }
      if (meta.gradient) {
        const g = meta.gradient
        mu[base + 30] = 1
        mu[base + 31] = g.mode
        mf.set([g.from[0] / 255, g.from[1] / 255, g.from[2] / 255, g.opacity], base + 32)
        mf.set([g.to[0] / 255, g.to[1] / 255, g.to[2] / 255, 0], base + 36)
        mf.set([g.line[0], g.line[1], g.line[2], 0], base + 40)
        mu[base + 44] = g.radial ? 1 : 0
        mu[base + 45] = g.reverse ? 1 : 0
      }
      if (meta.id === this.#activeId) activeIndex = index
    })
    device.queue.writeBuffer(this.#metaBuffer, 0, metas)
    const stroke = this.#strokeStyle
    const onMask = stroke?.target === 'mask'
    const p = COMPOSITE_PARAMS.writer()
      .set('origin', [dirty.x, dirty.y])
      .set('size', [dirty.w, dirty.h])
      .set('canvas', [this.width, this.height])
      .set('count', count)
      .set('activeIndex', activeIndex)
      .set('tool', stroke ? (onMask ? 1 : strokeCode(stroke)) : 0)
      .set('strokeOpacity', stroke?.opacity ?? 0)
      .set('selOn', this.#selBounds ? 1 : 0)
      .set('editMask', onMask ? 1 : 0)
      .set('selRect', this.#selRect())
      .set('region', [origin.x, origin.y])
      .set('level', level)
    if (stroke) p.set('color', strokeColor(stroke))
    if (stroke && onMask) p.set('gray', grayOf(stroke.color))
    if (stroke?.cloneOffset) p.set('cloneD', [stroke.cloneOffset[0], stroke.cloneOffset[1]])
    if (stroke?.cloneId) p.set('cloneSlot', this.slotOf(stroke.cloneId)).set('cloneOwn', 1)
    const float = this.#float
    if (float) {
      p.set('floatOn', float.inverse ? 2 : 1).set('fillOn', float.fill ? 1 : 0).set('floatD', [float.dx, float.dy])
      if (float.inverse) p.set('floatM', float.inverse.slice(0, 4)).set('floatT', float.inverse.slice(4, 6))
      if (float.fill) p.set('fill', float.fill.map((v) => v / 255))
    }
    const adjust = this.#adjust
    if (adjust && adjust.id === this.#activeId) {
      const au = adjustUniform(adjust.adj)
      p.set('adjKind', au.code).set('adjA', au.a).set('adjB', au.b)
    }
    if (this.#filter.on && target === this.#composite) p.set('filterOn', 1).set('filterO', this.#filter.origin)
    device.queue.writeBuffer(uniform, 0, p.data)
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
          { binding: 15, resource: this.#filter.texture.createView() },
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
    const data = new ArrayBuffer(192)
    const f = new Float32Array(data)
    const u = new Uint32Array(data)
    const sel = this.#selBounds
    f.set([canvas.width, canvas.height, this.width, this.height, view.panX, view.panY, view.zoom, view.dpr], 0)
    if (sel) f.set([sel.x, sel.y, sel.x + sel.w, sel.y + sel.h], 8)
    if (view.cursor) f.set([view.cursor.x, view.cursor.y, view.cursor.radius], 12)
    if (view.cursor?.roundness !== undefined && view.cursor.roundness < 1) {
      const a = ((view.cursor.angle ?? 0) * Math.PI) / 180
      f.set([Math.cos(a), Math.sin(a), view.cursor.roundness], 37)
    }
    f[15] = view.time
    f.set([BACKGROUND[0], BACKGROUND[1], BACKGROUND[2], 1], 16)
    u[20] = sel && !view.hideSelection ? 1 : 0
    u[21] = view.cursor ? 1 : 0
    u[22] = view.line ? 1 : 0
    if (view.line) f.set([view.line.x0, view.line.y0, view.line.x1, view.line.y1], 24)
    f.set(view.selectionOffset, 28)
    if (view.selectionInverse) {
      f.set(view.selectionInverse.slice(0, 6), 40)
      u[46] = 1
    }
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
    return { buffer, frame: ++this.#probeFrame, filter: this.#filter.on }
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
    // Full-resolution pages first: where they are missing the shader falls back to a
    // coarser level, which a golden at level 0 would report as drift (8K zoomed out).
    const loads: Promise<void>[] = []
    for (const meta of this.#order) {
      const slot = this.#slots.get(meta.id)
      if (slot === undefined || !meta.visible) continue
      if (meta.op !== 'end') for (const t of this.#layers.touch(slot, 0, rect)) loads.push(this.#request(meta.id, 'pixels', 0, t.tx, t.ty))
      if (meta.mask) for (const t of this.#masks.touch(slot, 0, rect)) loads.push(this.#request(meta.id, 'mask', 0, t.tx, t.ty))
    }
    await Promise.all(loads)
    this.#sync()
    const device = this.engine.device
    const target = this.#createComposite(rect.w, rect.h)
    const uniform = device.createBuffer({ label: 'composite readback', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    const encoder = device.createCommandEncoder({ label: 'readback' })
    this.#compositePass(encoder, target, uniform, rect, rect, 0)
    this.#submit(encoder)
    const out = await this.#readTexture(target, { x: 0, y: 0, w: rect.w, h: rect.h })
    target.destroy()
    uniform.destroy()
    return out
  }
}

// Where a Clone Stamp stroke over `rect` reads from, on the canvas (null when nowhere).
// Blur / Sharpen: the stroke rect grown by the 5x5 kernel's reach, clipped to the canvas.
function focusHalo(stroke: StrokeStyle, rect: Rect, width: number, height: number): Rect | null {
  if (stroke.tool !== 'blur' && stroke.tool !== 'sharpen') return null
  return intersect({ x: rect.x - 2, y: rect.y - 2, w: rect.w + 4, h: rect.h + 4 }, { x: 0, y: 0, w: width, h: height })
}

function cloneSourceRect(rect: Rect, offset: readonly [number, number], width: number, height: number): Rect | null {
  const r = intersect({ x: rect.x - offset[0], y: rect.y - offset[1], w: rect.w, h: rect.h }, { x: 0, y: 0, w: width, h: height })
  return r.w > 0 && r.h > 0 ? r : null
}

export function intersect(a: Rect, b: Rect): Rect {
  const x = Math.max(a.x, b.x)
  const y = Math.max(a.y, b.y)
  return { x, y, w: Math.max(0, Math.min(a.x + a.w, b.x + b.w) - x), h: Math.max(0, Math.min(a.y + a.h, b.y + b.h) - y) }
}

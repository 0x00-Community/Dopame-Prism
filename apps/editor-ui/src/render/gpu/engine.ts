import type { ProofLut } from '../../model/proofLut.ts'
import { type ColorProfileInfo, DISPLAY_XF_BYTES, type DisplaySpace, displaySpaceFor, displayTransformData, PROOF_BYTES, proofData, type ProofSetup, profileKey } from '../../model/colorProfile.ts'
import { sharpSampling, visibleDocRect } from '../../model/viewXf.ts'
import { perf } from '../../platform/perf.ts'
import { type DisplayBackend, displayLevel, type FloatMove, type LayerDisplayMeta, MAX_LEVEL, type PageKind, type PageLoader, type PrefixCheck, TILE, type ViewState } from '../../model/display.ts'
import type { Adjustment, FilterPreview, Rect, StrokeStyle } from '../../model/types.ts'
import { atlasBytes, LEVELS, levelRect, PageAtlas, pinnedBytes, shrinkAtlases, tilesOf } from './atlas.ts'
import type { BudgetAccount } from './budget.ts'
import { COMPOSITE_PARAMS } from './layout.ts'
import { adjustTable } from '../../model/adjustments.ts'
import { FilterPass, filterPlan, kindPlan } from './filter.ts'
import { union, clipRect, intersect } from '../../model/rect.ts'
import type { GpuEngine } from './device.ts'
import { grayOf, strokeCode, strokeColor, adjustUniform } from './uniforms.ts'
import { logProbe, readAtlas, readTexture } from './readback.ts'
import { PageStreamer, toBase } from './pageStreamer.ts'
import { StrokePipeline } from './stroke.ts'
import { programDepth } from '../../model/layerTree.ts'
import { GROUP_STACK } from './shaders/composite.ts'
import { MAX_BOARDS } from './shaders/display.ts'
import { type CompositeStat, firstChange, type Metas, MIN_CUT, prefixCut, sameRect, type Span } from './prefix.ts'
import { Verifier } from './verify.ts'
import { DisplayTimer, PassTimer } from './timers.ts'
import { nextRegion, type Region } from './region.ts'

export { GpuEngine } from './device.ts'

const META_STRIDE = 240
const BOARD_CODE = 9
const PREFIX_BPP = 16
const PREFIX_MARGIN = 2
const PREVIEW_LUT = 3 * 4096
const BACKGROUND: readonly [number, number, number] = [0x28 / 255, 0x28 / 255, 0x28 / 255]

const CONFIGURED = new WeakMap<GPUCanvasContext, DisplaySpace>()

const contains = (outer: Rect, inner: Rect): boolean => inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h

export class DocGpu implements DisplayBackend {
  readonly kind = 'gpu' as const
  readonly engine: GpuEngine
  readonly width: number
  readonly height: number
  readonly #layers: PageAtlas
  readonly #masks: PageAtlas
  readonly #levels: GPUBuffer
  #frame = 1
  readonly #pages: PageStreamer
  #float: FloatMove | null = null
  #hidden: string | null = null
  #capacity: number
  readonly #slots = new Map<string, number>()
  readonly #free: number[] = []
  #composite: GPUTexture
  #region: Region | null = null
  #visible: Rect = { x: 0, y: 0, w: 1, h: 1 }
  readonly #stroke: StrokePipeline
  #lut: GPUBuffer
  #disposed = false
  #layerLuts = new Map<string, number>()
  #selection: GPUTexture
  #selBounds: Rect | null = null
  #metaBuffer: GPUBuffer
  readonly #compositeUniform: GPUBuffer
  readonly #viewUniform: GPUBuffer
  readonly #colorUniform: GPUBuffer
  #colorKey = ''
  #space: DisplaySpace = 'srgb'
  #order: LayerDisplayMeta[] = []
  #activeId: string | null = null
  #transforms = new Map<string, { inverse: readonly number[]; smooth: boolean }>()
  #adjust: { id: string; adj: Adjustment } | null = null
  readonly #filter: FilterPass
  #dirty: Rect | null = null
  #context: GPUCanvasContext | null = null
  #canvas: HTMLCanvasElement | null = null
  #parkedLevel = 0
  readonly #account: BudgetAccount
  readonly #timer: PassTimer
  readonly #displayTimer: DisplayTimer
  #cut = 0
  #firstIndex = new Map<string, number>()
  #below: Rect | null = null
  #belowFresh = false
  #prefix: GPUTexture | null = null
  #prefixAt: { level: number; cut: number; rect: Rect } | null = null
  #prefixMetas: Uint32Array | null = null
  readonly #prefixPlaceholder: GPUTexture
  readonly #prefixUniform: GPUBuffer
  #stale: { rect: Rect; hole: Rect } | null = null
  #refused = ''
  #evictions = 0
  readonly #verify: Verifier

  constructor(engine: GpuEngine, width: number, height: number) {
    const device = engine.device
    this.engine = engine
    this.width = width
    this.height = height
    this.#capacity = 4
    this.#account = {
      label: `${width}x${height}`,
      held: () => atlasBytes([this.#layers, this.#masks]) + this.#prefixBytes,
      floor: (active) => pinnedBytes([this.#layers, this.#masks], active ? this.#frame : Infinity),
      shrink: (bytes, active) => this.#shrink(bytes, active),
      background: () => this.#park(),
    }
    const grant = (bytes: number) => engine.memory.request(this.#account, bytes)
    this.#layers = new PageAtlas(device, width, height, 'rgba8unorm', 0, GPUTextureUsage.STORAGE_BINDING, this.#capacity, grant)
    this.#masks = new PageAtlas(device, width, height, 'r8unorm', 255, GPUTextureUsage.RENDER_ATTACHMENT, this.#capacity, grant)
    engine.memory.register(this.#account)
    const g = this.#layers.geometry
    const lv = new Uint32Array([g.offset[0]!, g.offset[1]!, g.offset[2]!, g.offset[3]!, g.tilesX[0]!, g.tilesX[1]!, g.tilesX[2]!, g.tilesX[3]!, g.offset[4]!, g.tilesX[4]!, g.stride, 0])
    this.#levels = device.createBuffer({ label: 'levels', size: lv.byteLength, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    device.queue.writeBuffer(this.#levels, 0, lv)
    this.#composite = this.#createComposite(1, 1)
    this.#filter = new FilterPass(device, engine.filterPipelines)
    this.#selection = this.#createSelection(1, 1)
    this.#lut = device.createBuffer({ label: 'adjust lut', size: PREVIEW_LUT * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC })
    this.#stroke = new StrokePipeline(engine, width, height, {
      layers: this.#layers,
      masks: this.#masks,
      levels: this.#levels,
      pages: () => this.#pages,
      selection: () => this.#selection,
      selBounds: () => this.#selBounds,
      selRect: () => this.#selRect(),
      activeId: () => this.#activeId,
      order: () => this.#order,
      slot: (id) => this.#slots.get(id),
      slotOf: (id) => this.slotOf(id),
      scratch: (rect, format) => this.#scratch(rect, format),
      copyRegion: (encoder, atlas, slot, rect, dst) => this.#copyRegion(encoder, atlas, slot, rect, dst),
      createComposite: (w, h) => this.#createComposite(w, h),
      compositePass: (encoder, target, uniform, dirty, origin, level) => this.#compositePass(encoder, target, uniform, dirty, origin, level),
      downsample: (encoder, kind, slot, rect) => this.#downsample(encoder, kind, slot, rect),
      markLayer: (rect, id) => this.#markLayer(rect, id),
      sync: () => this.#sync(),
      submit: (encoder) => this.#submit(encoder),
      retire: (buffer) => this.#retired.push(buffer),
      retireTexture: (texture) => this.#retiredTextures.push(texture),
    })
    this.#metaBuffer = device.createBuffer({ label: 'metas', size: META_STRIDE * 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    const uniform = (label: string, size: number) => device.createBuffer({ label, size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#compositeUniform = uniform('composite', COMPOSITE_PARAMS.size)
    this.#prefixUniform = uniform('composite prefix', COMPOSITE_PARAMS.size)
    this.#timer = new PassTimer(device)
    this.#displayTimer = new DisplayTimer(device)
    this.#prefixPlaceholder = device.createTexture({ label: 'prefix placeholder', size: { width: 1, height: 1 }, format: 'rgba32float', usage: GPUTextureUsage.TEXTURE_BINDING })
    this.#viewUniform = uniform('view', 512)
    this.#colorUniform = uniform('display color', DISPLAY_XF_BYTES + PROOF_BYTES)
    device.queue.writeBuffer(this.#colorUniform, 0, displayTransformData(null))
    this.#pages = new PageStreamer({
      atlas: (kind) => this.#atlas(kind),
      slot: (id) => this.#slots.get(id),
      slotOf: (id) => this.slotOf(id),
      markDirty: (rect, id) => this.#markLayer(rect, id),
      usage: () => {
        const shared = this.#layers.sharedPages
        const maskShared = this.#masks.sharedPages
        return {
          base: this.#layers.pagesInUse,
          levels: this.#layers.levelPagesInUse,
          maskBase: this.#masks.pagesInUse,
          shared: shared.pages + maskShared.pages,
          sharedRefs: shared.refs + maskShared.refs,
          gpuBytes: this.engine.memory.used,
        }
      },
      focus: () => {
        const r = this.#region
        if (!r) return null
        const v = this.#visible
        const n = 2 ** r.level
        return { x: (v.x + v.w / 2) * n, y: (v.y + v.h / 2) * n, level: r.level }
      },
      frame: () => this.#frame,
      delay: () => {
        const d = this.engine.pageDelay
        return d ? d[0] + Math.random() * (d[1] - d[0]) : 0
      },
    })
    this.#verify = new Verifier({
      engine,
      layers: this.#layers,
      masks: this.#masks,
      frame: () => this.#frame,
      region: () => this.#region,
      view: (region) => this.#prefixView(region),
      cut: () => this.#cut,
      composite: () => this.#composite,
      dirty: () => this.#dirty !== null,
      disposed: () => this.#disposed,
      evicted: () => this.#layers.evictions + this.#masks.evictions - this.#evictions,
      prefix: () => ({ at: this.#prefixAt, cached: this.#prefixAt !== null && this.#prefixMetas !== null, texture: this.#prefix }),
      order: () => this.#order,
      slot: (id) => this.#slots.get(id),
      filterOn: () => this.#filter.on,
      createComposite: (w, h) => this.#createComposite(w, h),
      compositePass: (encoder, target, uniform, dirty, origin, level, span) => this.#compositePass(encoder, target, uniform, dirty, origin, level, span),
      writeMetas: () => this.#writeMetas(),
      submit: (encoder) => this.#submit(encoder),
      retire: (buffer) => this.#retired.push(buffer),
      retireTexture: (texture) => this.#retiredTextures.push(texture),
    })
  }

  get memoryBytes(): number {
    const composite = this.#composite.width * this.#composite.height * 4
    return this.#layers.bytes + this.#masks.bytes + composite + this.#prefixBytes + this.#stroke.strokes.buffer.size + this.#selection.width * this.#selection.height
  }

  get #prefixBytes(): number {
    return this.#prefix ? this.#prefix.width * this.#prefix.height * PREFIX_BPP : 0
  }

  #dropPrefix(): void {
    this.#prefix?.destroy()
    this.#prefix = null
    this.#prefixAt = null
    this.#prefixMetas = null
  }

  get residentPages(): { layers: number; masks: number; stroke: number; level: number; view: number } {
    return {
      layers: this.#layers.pagesInUse,
      masks: this.#masks.pagesInUse,
      stroke: this.#stroke.strokes.pages,
      level: this.#region?.level ?? 0,
      view: this.#composite.width * this.#composite.height,
    }
  }

  get levelPages(): { layers: number; masks: number; inflight: number } {
    return { layers: this.#layers.levelPagesInUse, masks: this.#masks.levelPagesInUse, inflight: this.#pages.inflight }
  }

  setLoader(loader: PageLoader, onLoaded: () => void): void {
    this.#pages.setLoader(loader, onLoaded)
  }

  #idOf(slot: number): string | null {
    for (const [id, s] of this.#slots) if (s === slot) return id
    return null
  }

  #atlas(kind: PageKind): PageAtlas {
    return kind === 'mask' ? this.#masks : this.#layers
  }

  warm(ids: readonly string[]): Promise<void> {
    return this.#pages.warm(ids)
  }

  settle(): Promise<number> {
    return this.#pages.settle()
  }

  #residency(): void {
    const region = this.#region
    if (!region) return
    this.#frame++
    this.#layers.frame = this.#frame
    this.#masks.frame = this.#frame
    const rect = this.#visible
    const cloneId = this.#stroke.style?.cloneId
    if (cloneId) {
      for (const t of this.#layers.touch(this.slotOf(cloneId), region.level, rect)) void this.#pages.request(cloneId, 'pixels', region.level, t.tx, t.ty, true)
    }
    for (const meta of this.#order) {
      const op = meta.op ?? 'layer'
      if (!meta.visible || (op !== 'layer' && op !== 'adjust' && op !== 'quickmask' && !(op === 'end' && meta.mask))) continue
      const slot = this.#slots.get(meta.id)
      if (slot === undefined) continue
      const transformed = this.#transforms.has(meta.id)
      const want = transformed ? { x: 0, y: 0, w: this.#layers.geometry.width[region.level]!, h: this.#layers.geometry.height[region.level]! } : rect
      if (op === 'layer') {
        for (const t of this.#layers.touch(slot, region.level, want)) void this.#pages.request(meta.id, 'pixels', region.level, t.tx, t.ty, true)
        this.#layers.touch(slot, LEVELS - 1, levelRect(toBase(want, region.level), LEVELS - 1))
      }
      const filter = this.#filter.target
      if (op === 'layer' && filter?.id === meta.id) {
        const plan = kindPlan(filter.params, region.level) ?? filterPlan(filter.params.radius, region.level)
        const margin = plan.taps * 2 ** (plan.level - region.level)
        const around = { x: want.x - margin, y: want.y - margin, w: want.w + 2 * margin, h: want.h + 2 * margin }
        const source = filter.params.kind === 'warp' && filter.params.box ? filter.params.box : null
        const rect = levelRect(union(toBase(around, region.level), source)!, plan.level)
        for (const t of this.#layers.touch(slot, plan.level, rect)) void this.#pages.request(meta.id, 'pixels', plan.level, t.tx, t.ty, true)
      }
      if (meta.mask) for (const t of this.#masks.touch(slot, region.level, want)) void this.#pages.request(meta.id, 'mask', region.level, t.tx, t.ty, true)
    }
  }

  #shrink(bytes: number, active: boolean): void {
    const t0 = performance.now()
    const before = atlasBytes([this.#layers, this.#masks])
    this.#dropPrefix()
    const done = shrinkAtlases([this.#layers, this.#masks], bytes, active ? this.#frame : Infinity)
    perf.span('gpu', 'shrink', performance.now() - t0, { doc: this.#account.label, active, target: bytes, before, after: done.bytes, evicted: done.evicted })
  }

  #park(): void {
    this.#pages.park()
    this.#dropPrefix()
    this.#stale = null
    if (!this.#region) return
    this.#parkedLevel = this.#region.level
    this.#region = null
    this.#composite.destroy()
    this.#composite = this.#createComposite(1, 1)
  }

  invalidate(id: string, rect: Rect, bounds: Rect | null, kind: PageKind = 'pixels'): void {
    const slot = this.slotOf(id)
    this.#pages.invalidate(kind, id)
    this.#atlas(kind).markMissing(slot, rect, bounds)
    this.#markLayer(rect, id)
  }

  residentRects(id: string, rect: Rect, kind: PageKind = 'pixels', cover: Rect | null = null): Array<{ level: number; rect: Rect }> {
    const slot = this.#slots.get(id)
    if (slot === undefined) return []
    const atlas = this.#atlas(kind)
    const shown = this.displayLevel
    const levels = [0, ...(shown > 0 ? [shown] : [])]
    const covered = cover ? intersect(rect, cover) : null
    const out: Array<{ level: number; rect: Rect }> = []
    const g = atlas.geometry
    for (const level of levels) {
      const seen = new Set<string>()
      const add = (tx: number, ty: number) => {
        const key = `${tx},${ty}`
        if (seen.has(key)) return
        seen.add(key)
        const x = tx * TILE
        const y = ty * TILE
        out.push({ level, rect: { x, y, w: Math.min(TILE, g.width[level]! - x), h: Math.min(TILE, g.height[level]! - y) } })
      }
      for (const t of tilesOf(levelRect(rect, level), g.width[level]!, g.height[level]!)) {
        const e = atlas.entry(slot, level, t.tx, t.ty)
        if (e !== 0 && e !== 0xffffffff) add(t.tx, t.ty)
      }
      if (level === shown && covered && covered.w > 0 && covered.h > 0) {
        for (const t of tilesOf(levelRect(covered, level), g.width[level]!, g.height[level]!)) add(t.tx, t.ty)
      }
    }
    return out
  }

  uploadAt(id: string, kind: PageKind, level: number, rect: Rect, bytes: Uint8Array): void {
    const atlas = this.#atlas(kind)
    const g = atlas.geometry
    atlas.write(this.slotOf(id), rect, bytes, rect.w * atlas.bpp, g.width[level]!, g.height[level]!, level)
    this.#markLayer(toBase(rect, level), id)
  }

  dropLevels(id: string, rect: Rect, keep: readonly number[], kind: PageKind = 'pixels'): void {
    const slot = this.#slots.get(id)
    if (slot === undefined) return
    const atlas = this.#atlas(kind)
    for (let level = 0; level < LEVELS; level++) if (!keep.includes(level)) atlas.markMissing(slot, rect, { x: 0, y: 0, w: this.width, h: this.height }, level)
    if (!this.#isAbove(id)) this.#below = union(this.#below, clipRect(rect, this.width, this.height))
  }

  unpin(id: string): void {
    const slot = this.#slots.get(id)
    if (slot === undefined) return
    this.#layers.unpin(slot)
    this.#masks.unpin(slot)
  }

  get displayLevel(): number {
    return this.#region?.level ?? this.#parkedLevel
  }

  #downsample(encoder: GPUCommandEncoder, kind: PageKind, slot: number, rect: Rect): void {
    const atlas = this.#atlas(kind)
    const device = this.engine.device
    const levels: Array<{ level: number; r: Rect }> = []
    for (let level = 1; level < LEVELS; level++) {
      const r = levelRect(rect, level)
      const ready = atlas.claimLevel(slot, level, r)
      if (ready.length === 0) continue
      if (atlas.sharedIn(slot, r, level)) for (const t of ready) levels.push({ level, r: t.rect })
      else levels.push({ level, r })
    }
    for (const { level, r } of levels) {
      atlas.assertPrivate(slot, r, level)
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
    const level = displayLevel(view.zoom, view.dpr, MAX_LEVEL)
    const n = 2 ** level
    const lw = Math.ceil(this.width / n)
    const lh = Math.ceil(this.height / n)
    const clampTo = (v: number, hi: number) => Math.max(0, Math.min(hi, v))
    const seen = visibleDocRect(view, view.dpr, cw, ch)
    let x0 = clampTo(Math.floor(seen.x0 / n), lw)
    let y0 = clampTo(Math.floor(seen.y0 / n), lh)
    let x1 = clampTo(Math.ceil(seen.x1 / n), lw)
    let y1 = clampTo(Math.ceil(seen.y1 / n), lh)
    if (x1 <= x0 || y1 <= y0) [x0, y0, x1, y1] = [0, 0, Math.min(1, lw), Math.min(1, lh)]
    this.#visible = { x: x0, y: y0, w: x1 - x0, h: y1 - y0 }
    const next = nextRegion(level, lw, lh, x0, y0, x1, y1, this.#region)
    if (!next) return
    if (this.#composite.width !== next.w || this.#composite.height !== next.h) {
      this.#composite.destroy()
      this.#composite = this.#createComposite(next.w, next.h)
    }
    this.#region = next
    this.#stale = null
    this.#dirty = { x: 0, y: 0, w: this.width, h: this.height }
    perf.span('gpu', 'region', 0, { level, w: next.w, h: next.h, base: this.#layers.pagesInUse, levels: this.#layers.levelPagesInUse, budget: this.engine.memory.total, used: this.engine.memory.used })
  }

  attach(canvas: HTMLCanvasElement): void {
    if (this.#canvas === canvas) return
    const context = canvas.getContext('webgpu')
    if (!context) throw new Error('canvas.getContext("webgpu") returned null')
    CONFIGURED.delete(context)
    this.#configure(context)
    this.#context = context
    this.#canvas = canvas
  }

  get disposed(): boolean {
    return this.#disposed
  }

  destroy(): void {
    if (this.#disposed) return
    this.#disposed = true
    this.engine.memory.unregister(this.#account)
    this.#pages.dispose()
    this.#lut.destroy()
    this.#compositeUniform.destroy()
    this.#prefixUniform.destroy()
    this.#prefixPlaceholder.destroy()
    this.#timer.destroy()
    this.#displayTimer.destroy()
    this.#dropPrefix()
    this.#viewUniform.destroy()
    this.#colorUniform.destroy()
    this.#lutBuffer?.destroy()
    for (const b of this.#retired) b.destroy()
    this.#retired = []
    for (const t of this.#retiredTextures) t.destroy()
    this.#retiredTextures = []
    this.#layers.destroy()
    this.#masks.destroy()
    this.#levels.destroy()
    this.#composite.destroy()
    this.#filter.destroy()
    this.#stroke.destroy()
    this.#selection.destroy()
    this.#metaBuffer.destroy()
  }

  #createSelection(width: number, height: number): GPUTexture {
    return this.engine.device.createTexture({ label: 'selection', size: { width, height }, format: 'r8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST })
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
    this.#markLayer(rect, id)
  }

  readMask(id: string, rect: Rect): Promise<Uint8Array> {
    return readAtlas(this.engine.device, this.#masks, this.#slots.get(id), rect, this.width, this.height)
  }

  setHidden(id: string | null): void {
    if (this.#hidden === id) return
    const all = { x: 0, y: 0, w: this.width, h: this.height }
    if ((this.#hidden === null || this.#isAbove(this.#hidden)) && (id === null || this.#isAbove(id))) this.#markAbove(all)
    else this.markDirty(all)
    this.#hidden = id
  }

  setFloat(move: FloatMove | null): void {
    this.#float = move
    this.#markAbove({ x: 0, y: 0, w: this.width, h: this.height })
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
    if (!this.#isAbove(id)) this.#below = { x: 0, y: 0, w: this.width, h: this.height }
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
    this.#markLayer(rect, id)
  }

  clearLayer(id: string): void {
    const slot = this.slotOf(id)
    this.#layers.dropSlot(slot)
    this.#markLayer({ x: 0, y: 0, w: this.width, h: this.height }, id)
  }

  setLayers(order: readonly LayerDisplayMeta[], activeId: string | null): void {
    const first = firstChange(this.#order, order)
    const changed = first >= 0
    const cut = prefixCut(order, activeId)
    const kept = cut === this.#cut && (!changed || first >= cut)
    this.#order = [...order]
    this.#activeId = activeId
    this.#cut = cut
    this.#firstIndex.clear()
    order.forEach((m, i) => {
      if (!this.#firstIndex.has(m.id)) this.#firstIndex.set(m.id, i)
    })
    const depth = programDepth(order)
    if (depth > GROUP_STACK && depth !== this.#warnedDepth) {
      this.#warnedDepth = depth
      console.log(`[gpu] groups nest ${depth} deep, deeper than the ${GROUP_STACK} the display shader holds: the canvas preview will differ from the document`)
    }
    for (const meta of order) if ((meta.op ?? 'layer') === 'layer' || meta.op === 'adjust' || meta.op === 'quickmask' || (meta.op === 'end' && meta.mask)) this.slotOf(meta.id)
    if (changed) this.#writeLayerLuts()
    const all = { x: 0, y: 0, w: this.width, h: this.height }
    if (changed && kept) this.#markAbove(all)
    else if (changed) this.markDirty(all)
    else if (!kept) this.#below = all
  }

  #warnedDepth = 0

  #writeLayerLuts(): void {
    const tables: Array<{ id: string; table: readonly number[] }> = []
    for (const m of this.#order) {
      const table = m.op === 'adjust' && m.adjust ? adjustTable(m.adjust) : null
      if (table) tables.push({ id: m.id, table })
      if (m.gradient?.table) tables.push({ id: `${m.id}#gradient`, table: m.gradient.table })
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
    this.#markLayer({ x: 0, y: 0, w: this.width, h: this.height }, id)
  }

  get selectionBounds(): Rect | null {
    return this.#selBounds
  }

  setColor(profile: ColorProfileInfo | null): void {
    const space = displaySpaceFor(profile, this.engine.wideOutput)
    const key = profileKey(profile, space)
    if (key === this.#colorKey || this.#disposed) return
    this.#colorKey = key
    this.#space = space
    this.engine.device.queue.writeBuffer(this.#colorUniform, 0, displayTransformData(profile, space))
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  #proof: ProofSetup | null = null
  #proofLut: ProofLut | null = null
  #gamutWarn = false
  #lutBuffer: GPUBuffer | null = null

  setProof(setup: ProofSetup | null): void {
    if (setup === this.#proof || this.#disposed) return
    this.#proof = setup
    this.#writeProof()
  }

  setProofLut(lut: ProofLut | null, warn: boolean): void {
    if ((lut === this.#proofLut && warn === this.#gamutWarn) || this.#disposed) return
    if (lut !== this.#proofLut && lut) {
      const bytes = lut.nodes.byteLength
      if (!this.#lutBuffer || this.#lutBuffer.size !== bytes) {
        this.#lutBuffer?.destroy()
        this.#lutBuffer = this.engine.device.createBuffer({ label: 'proof lut', size: bytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.engine.device.queue.writeBuffer(this.#lutBuffer, 0, lut.nodes)
    }
    this.#proofLut = lut
    this.#gamutWarn = warn
    this.#writeProof()
  }

  #writeProof(): void {
    const size = this.#proofLut && this.#lutBuffer ? this.#proofLut.size : 0
    this.engine.device.queue.writeBuffer(this.#colorUniform, DISPLAY_XF_BYTES, proofData(this.#proof, size, this.#gamutWarn))
    this.markDirty({ x: 0, y: 0, w: this.width, h: this.height })
  }

  get displaySpace(): DisplaySpace {
    return this.#space
  }

  #configure(context: GPUCanvasContext): void {
    if (CONFIGURED.get(context) === this.#space) return
    context.configure({ device: this.engine.device, format: this.engine.format, alphaMode: 'opaque', colorSpace: this.#space })
    CONFIGURED.set(context, this.#space)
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
    this.#markAbove({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setFilter(id: string | null, params: FilterPreview | null): void {
    this.#filter.set(id, params)
    this.#markAbove({ x: 0, y: 0, w: this.width, h: this.height })
  }

  async readFilterPreview(): Promise<{ rect: Rect; rgba: Uint8Array } | null> {
    const filter = this.#filter
    if (!filter.on || !filter.exact) return null
    const [ox, oy] = filter.origin
    const rect = intersect(this.#visible, { x: ox, y: oy, w: filter.texture.width, h: filter.texture.height })
    if (rect.w <= 0 || rect.h <= 0) return null
    const rgba = await readTexture(this.engine.device, filter.texture, { x: rect.x - ox, y: rect.y - oy, w: rect.w, h: rect.h }, (e) => this.#submit(e))
    return { rect, rgba }
  }

  #filterSources(): { layers: PageAtlas; levels: GPUBuffer; slot: number } | null {
    const target = this.#filter.target
    const slot = target && target.id === this.#activeId ? this.#slots.get(target.id) : undefined
    return slot === undefined ? null : { layers: this.#layers, levels: this.#levels, slot }
  }

  bakeAdjust(id: string, rect: Rect, adj: Adjustment): void {
    const slot = this.#slots.get(id)
    let r = clipRect(rect, this.width, this.height)
    if (r && this.#selBounds) r = clipRect(intersect(r, this.#selBounds), this.width, this.height)
    if (slot === undefined || !r) return
    const device = this.engine.device
    this.#writeLut(adj)
    this.#layers.unshare(slot, r)
    this.#layers.assertPrivate(slot, r)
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
    this.#markLayer(r, id)
  }

  markDirty(rect: Rect): void {
    const clipped = clipRect(rect, this.width, this.height)
    if (!clipped) return
    this.#dirty = union(this.#dirty, clipped)
    this.#below = union(this.#below, clipped)
    this.#belowFresh = true
  }

  #markAbove(rect: Rect): void {
    const clipped = clipRect(rect, this.width, this.height)
    if (clipped) this.#dirty = union(this.#dirty, clipped)
  }

  #isAbove(id: string): boolean {
    const at = this.#firstIndex.get(id)
    return at !== undefined && this.#cut >= MIN_CUT && at >= this.#cut
  }

  #markLayer(rect: Rect, id: string | null): void {
    if (id !== null && this.#isAbove(id)) this.#markAbove(rect)
    else this.markDirty(rect)
  }

  get stroking(): boolean {
    return this.#stroke.stroking
  }

  beginStroke(style: StrokeStyle): void {
    this.#stroke.beginStroke(style)
  }

  recolorStroke(color: readonly [number, number, number]): void {
    this.#stroke.recolorStroke(color)
  }

  addDualDabs(dabs: readonly number[]): void {
    this.#stroke.addDualDabs(dabs)
  }

  addDabs(dabs: readonly number[], shapes?: readonly number[], colors?: readonly number[]): void {
    this.#stroke.addDabs(dabs, shapes, colors)
  }

  endStroke(): Promise<Rect | null> {
    return this.#stroke.endStroke()
  }

  #retired: GPUBuffer[] = []

  #sync(): void {
    this.#layers.sync()
    this.#masks.sync()
    this.#stroke.strokes.sync()
  }

  #submit(encoder: GPUCommandEncoder): void {
    this.#sync()
    this.engine.device.queue.submit([encoder.finish()])
    for (const b of this.#retired) b.destroy()
    this.#retired = []
    for (const t of this.#retiredTextures) t.destroy()
    this.#retiredTextures = []
  }

  #retiredTextures: GPUTexture[] = []

  #encodeComposite(encoder: GPUCommandEncoder): CompositeStat | null {
    const region = this.#region
    if (!region) return null
    const view = this.#prefixView(region)
    let rect: Rect | null = null
    const stale = this.#stale
    if (stale && !sameRect(stale.hole, view)) {
      rect = stale.rect
      this.#stale = null
    }
    const dirty = this.#dirty
    if (!dirty && !rect) return null
    this.#dirty = null
    const wasOn = this.#filter.on
    const on = dirty ? this.#filter.update(encoder, region, this.#filterSources(), (b) => this.#retired.push(b)) : wasOn
    rect = on || wasOn ? region : union(rect, dirty ? this.#toLevel(dirty, region) : null)
    if (!rect) return null
    const evictions = this.#layers.evictions + this.#masks.evictions
    if (evictions !== this.#evictions) {
      this.#evictions = evictions
      this.#below = { x: 0, y: 0, w: this.width, h: this.height }
    }
    const fresh = this.#belowFresh
    this.#belowFresh = false
    const cut = this.#cut
    const metas = this.#writeMetas()
    const count = this.#order.length
    const full = (mode: CompositeStat['mode']): CompositeStat => {
      const all = union(rect, this.#stale?.rect ?? null)!
      this.#stale = null
      this.#compositePass(encoder, this.#composite, this.#compositeUniform, all, region, region.level, { metas })
      return { mode, metas: count, cut, px: all.w * all.h, prefixPx: 0, upperPx: 0 }
    }
    if (!this.engine.prefixCache) return full('off')
    if (cut < MIN_CUT || view.w <= 0 || view.h <= 0) return full('none')
    if (fresh) return full('below')
    const target = this.#ensurePrefix(view, region.level, cut)
    if (!target) return full('budget')
    const words = cut * (META_STRIDE / 4)
    const known = this.#prefixMetas
    if (!known || known.length !== words || known.some((v, i) => v !== metas.words[i])) this.#below = { x: 0, y: 0, w: this.width, h: this.height }
    const below = this.#below ? intersect(this.#toLevel(this.#below, region) ?? { x: 0, y: 0, w: 0, h: 0 }, view) : null
    this.#below = null
    let prefixPx = 0
    if (below && below.w > 0 && below.h > 0) {
      this.#compositePass(encoder, target, this.#prefixUniform, below, view, region.level, { metas, end: cut, prefix: true })
      this.#prefixMetas = metas.words.slice(0, words)
      prefixPx = below.w * below.h
    }
    const inner = intersect(rect, view)
    if (inner.w > 0 && inner.h > 0) this.#compositePass(encoder, this.#composite, this.#compositeUniform, inner, region, region.level, { metas, start: cut, prefixAt: view })
    if (!contains(view, rect)) this.#stale = { rect: union(this.#stale?.rect ?? null, rect)!, hole: view }
    return { mode: prefixPx > 0 ? 'build' : 'hit', metas: count, cut, px: inner.w * inner.h, prefixPx, upperPx: inner.w * inner.h }
  }

  #toLevel(r: Rect, region: Rect & { level: number }): Rect | null {
    const n = 2 ** region.level
    const x0 = Math.max(region.x, Math.floor(r.x / n))
    const y0 = Math.max(region.y, Math.floor(r.y / n))
    const x1 = Math.min(region.x + region.w, Math.ceil((r.x + r.w) / n))
    const y1 = Math.min(region.y + region.h, Math.ceil((r.y + r.h) / n))
    return x1 > x0 && y1 > y0 ? { x: x0, y: y0, w: x1 - x0, h: y1 - y0 } : null
  }

  #prefixView(region: Rect): Rect {
    const v = this.#visible
    return intersect({ x: v.x - PREFIX_MARGIN, y: v.y - PREFIX_MARGIN, w: v.w + 2 * PREFIX_MARGIN, h: v.h + 2 * PREFIX_MARGIN }, region)
  }

  #ensurePrefix(view: Rect, level: number, cut: number): GPUTexture | null {
    const at = this.#prefixAt
    const tex = this.#prefix
    const fits = tex && tex.width >= view.w && tex.height >= view.h && tex.width * tex.height <= 2 * view.w * view.h
    if (!fits) {
      this.#dropPrefix()
      const w = Math.min(this.#region?.w ?? view.w, view.w + 64)
      const h = Math.min(this.#region?.h ?? view.h, view.h + 64)
      const key = `${w}x${h}@${this.engine.memory.total}`
      if (key === this.#refused) return null
      if (!this.engine.memory.request(this.#account, w * h * PREFIX_BPP)) {
        this.#refused = key
        return null
      }
      this.#refused = ''
      this.#prefix = this.engine.device.createTexture({
        label: `composite prefix ${w}x${h}`,
        size: { width: w, height: h },
        format: 'rgba32float',
        usage: GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_SRC,
      })
    }
    if (!fits || !at || at.level !== level || at.cut !== cut || !sameRect(at.rect, view)) {
      this.#prefixAt = { level, cut, rect: view }
      this.#prefixMetas = null
    }
    return this.#prefix
  }

  #writeMetas(): Metas {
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
      mf[base + 48] = meta.fill ?? 1
      if (meta.blendIf) {
        mu[base + 49] = 1
        mu.set(meta.blendIf, base + 52)
      }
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
      if (meta.op === 'quickmask') mu[base + 15] = meta.solo ? 1 : 0
      if (meta.board && (meta.op === 'begin' || meta.op === 'end')) {
        const owner = meta.op === 'begin' ? meta.id.slice(0, -'#begin'.length) : meta.id
        const moved = this.#transforms.get(owner)?.inverse
        const r = meta.board.rect
        const f = meta.board.fill
        mu[base + 15] = BOARD_CODE
        mf.set([r.x - (moved ? moved[4]! : 0), r.y - (moved ? moved[5]! : 0), r.w, r.h], base + 16)
        mf.set([f[0] / 255, f[1] / 255, f[2] / 255, f[3] / 255], base + 20)
      }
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
        const lut = g.table ? this.#layerLuts.get(`${meta.id}#gradient`) : undefined
        mu[base + 30] = lut === undefined ? 1 : 2 + lut
        mu[base + 31] = g.mode
        mf.set([g.from[0] / 255, g.from[1] / 255, g.from[2] / 255, g.opacity], base + 32)
        mf.set([g.to[0] / 255, g.to[1] / 255, g.to[2] / 255, g.toAlpha], base + 36)
        mf.set([g.line[0], g.line[1], g.line[2], g.fromAlpha], base + 40)
        mu[base + 44] = g.style
        mu[base + 45] = g.reverse ? 1 : 0
        mf.set(g.dir, base + 50)
      }
      if (meta.id === this.#activeId) activeIndex = index
    })
    device.queue.writeBuffer(this.#metaBuffer, 0, metas)
    return { words: mu, active: activeIndex }
  }

  #compositePass(encoder: GPUCommandEncoder, target: GPUTexture, uniform: GPUBuffer, dirty: Rect, origin: { x: number; y: number }, level: number, span: Span = {}): void {
    const device = this.engine.device
    const metas = span.metas ?? this.#writeMetas()
    const count = span.end ?? this.#order.length
    const start = span.start ?? 0
    const activeIndex = span.prefix ? 0xffffffff : metas.active
    const stroke = this.#stroke.style
    const onMask = stroke?.target === 'mask'
    const p = COMPOSITE_PARAMS.writer()
      .set('origin', [dirty.x, dirty.y])
      .set('size', [dirty.w, dirty.h])
      .set('canvas', [this.width, this.height])
      .set('count', count)
      .set('start', start)
      .set('prefixO', span.prefixAt ? [span.prefixAt.x, span.prefixAt.y] : [0, 0])
      .set('activeIndex', activeIndex)
      .set('tool', stroke ? (onMask ? 1 : strokeCode(stroke)) : 0)
      .set('strokeOpacity', stroke?.opacity ?? 0)
      .set('selOn', this.#selBounds ? 1 : 0)
      .set('editMask', onMask ? 1 : 0)
      .set('selRect', this.#selRect())
      .set('region', [origin.x, origin.y])
      .set('level', level)
    if (stroke) p.set('color', strokeColor(stroke))
    if (stroke?.tipColors && this.#stroke.strokes.color) p.set('tipColors', 1)
    if (stroke?.paintMode) p.set('strokeMode', stroke.paintMode)
    if (stroke?.wet) p.set('strokeWet', 1)
    if (stroke?.sampleAll && this.#stroke.merged) p.set('sampleAll', 1)
    if (stroke && onMask) p.set('gray', grayOf(stroke.color))
    if (stroke?.cloneOffset) p.set('cloneD', [stroke.cloneOffset[0], stroke.cloneOffset[1]])
    if (stroke?.cloneId) p.set('cloneSlot', this.slotOf(stroke.cloneId)).set('cloneOwn', 1)
    if (stroke?.cloneTransform) p.set('cloneXf', 1).set('cloneM', stroke.cloneTransform.slice(0, 4)).set('cloneT', stroke.cloneTransform.slice(4, 6))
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
    if (this.#filter.on && target === this.#composite) p.set('filterOn', this.#filter.target?.params.whole ? 2 : 1).set('filterO', this.#filter.origin)
    device.queue.writeBuffer(uniform, 0, p.data)
    const pass = encoder.beginComputePass({ label: 'composite', ...(target === this.#composite || target === this.#prefix ? this.#timer.writes() : {}) })
    const pipeline = span.prefix ? this.engine.prefixPipeline : this.engine.compositePipeline
    pass.setPipeline(pipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: pipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: this.#layers.texture.createView({ dimension: '2d-array' }) },
          { binding: 1, resource: { buffer: this.#metaBuffer } },
          { binding: 2, resource: { buffer: this.#stroke.strokes.buffer } },
          { binding: 3, resource: target.createView() },
          { binding: 4, resource: { buffer: uniform } },
          { binding: 5, resource: this.#selection.createView() },
          { binding: 6, resource: this.#masks.texture.createView({ dimension: '2d-array' }) },
          { binding: 7, resource: { buffer: this.#lut } },
          { binding: 8, resource: { buffer: this.#layers.table } },
          { binding: 9, resource: { buffer: this.#masks.table } },
          { binding: 10, resource: { buffer: this.#stroke.strokes.table } },
          { binding: 12, resource: this.#layers.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 13, resource: this.#masks.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 14, resource: { buffer: this.#levels } },
          { binding: 15, resource: this.#filter.texture.createView() },
          { binding: 16, resource: { buffer: this.#stroke.colors } },
          { binding: 17, resource: this.#stroke.mergedView.createView() },
          { binding: 18, resource: (span.start && this.#prefix ? this.#prefix : this.#prefixPlaceholder).createView() },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(dirty.w / 8), Math.ceil(dirty.h / 8))
    pass.end()
  }

  frame(view: ViewState): void {
    if (this.#disposed) return
    const context = this.#context
    const canvas = this.#canvas
    if (!context || !canvas || canvas.width === 0 || canvas.height === 0) return
    this.#configure(context)
    if (this.engine.memory.activate(this.#account)) {
      const m = this.engine.memory
      perf.span('gpu', 'activate', 0, { t: Math.round(performance.now()), doc: this.#account.label, held: this.#account.held(), used: m.used, total: m.total, docs: m.report().accounts.length })
    }
    const t0 = performance.now()
    const device = this.engine.device
    const encoder = device.createCommandEncoder({ label: 'frame' })
    this.#stroke.encode(encoder)
    this.#updateRegion(view, canvas.width, canvas.height)
    this.#residency()
    const timing = perf.logging ? this.#timer.begin() : null
    const stat = this.#encodeComposite(encoder)
    const verify = this.engine.prefixVerify && stat && (stat.mode === 'hit' || stat.mode === 'build') ? this.#verify.encodeFrame(encoder, stat) : null
    const data = new ArrayBuffer(512)
    const f = new Float32Array(data)
    const u = new Uint32Array(data)
    const sel = this.#selBounds
    const boards = view.artboards ?? []
    boards.slice(0, MAX_BOARDS).forEach((r, i) => f.set([r.x, r.y, r.w, r.h], 64 + i * 4))
    const ov = view.cloneOverlay
    if (ov) {
      f.set(ov.m.slice(0, 6), 52)
      f[58] = ov.opacity
      u[59] = 1 | (ov.clip ? 2 : 0) | (ov.invert ? 4 : 0)
      if (ov.clip) f.set(ov.clip, 60)
    }
    f.set([view.checker.cell, view.checker.light, view.checker.dark, boards.length], 48)
    f.set([canvas.width, canvas.height, this.width, this.height, view.panX, view.panY, view.zoom, view.dpr], 0)
    if (sel) f.set([sel.x, sel.y, sel.x + sel.w, sel.y + sel.h], 8)
    if (view.cursor) f.set([view.cursor.x, view.cursor.y, view.cursor.radius], 12)
    if (view.cursor?.roundness !== undefined && view.cursor.roundness < 1) {
      const a = ((view.cursor.angle ?? 0) * Math.PI) / 180
      f.set([Math.cos(a), Math.sin(a), view.cursor.roundness], 37)
    }
    f[15] = view.time
    const bg = view.background ? view.background.map((c) => c / 255) : BACKGROUND
    f.set([bg[0]!, bg[1]!, bg[2]!, 1], 16)
    u[20] = sel && !view.hideSelection ? 1 : 0
    u[21] = view.cursor ? 1 : 0
    u[22] = view.line ? 1 : 0
    u[23] = view.selectionView ?? 0
    if (view.line) f.set([view.line.x0, view.line.y0, view.line.x1, view.line.y1], 24)
    f.set(view.selectionOffset, 28)
    const turn = ((view.rotation ?? 0) * Math.PI) / 180
    f.set([Math.cos(turn), Math.sin(turn)], 30)
    u[47] = (view.flip ? 1 : 0) | (view.zoom * view.dpr >= 1 && !sharpSampling(view, view.dpr) ? 2 : 0)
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
      ...this.#displayTimer.writes(),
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
          { binding: 4, resource: { buffer: this.#colorUniform } },
          { binding: 5, resource: { buffer: this.#lutBuffer ?? this.engine.emptyStorage } },
        ],
      }),
    )
    pass.draw(3)
    pass.end()
    this.#displayTimer.resolve(encoder)
    const probe = this.#verify.probe(encoder)
    if (timing && stat) this.#timer.resolve(encoder)
    this.#submit(encoder)
    perf.sample('gpu:encode', performance.now() - t0)
    if (timing && stat) this.#timer.report(stat, this.#region?.level ?? 0)
    else if (timing) this.#timer.cancel()
    this.#displayTimer.report({ w: canvas.width, h: canvas.height, proof: this.#proofLut && this.#lutBuffer ? this.#proofLut.size : 0, mode: this.#proof ?? 'off', warn: this.#gamutWarn })
    if (probe) void logProbe(probe)
    if (verify) void verify()
  }

  checkPrefix(): Promise<PrefixCheck | null> {
    return this.#verify.check()
  }

  async readPixels(source: 'composite' | { layer: string }, rect: Rect): Promise<Uint8Array> {
    if (source !== 'composite') return readAtlas(this.engine.device, this.#layers, this.#slots.get(source.layer), rect, this.width, this.height)
    const loads: Promise<void>[] = []
    for (const meta of this.#order) {
      const slot = this.#slots.get(meta.id)
      if (slot === undefined || !meta.visible) continue
      if (meta.op !== 'end') for (const t of this.#layers.touch(slot, 0, rect)) loads.push(this.#pages.request(meta.id, 'pixels', 0, t.tx, t.ty))
      if (meta.mask) for (const t of this.#masks.touch(slot, 0, rect)) loads.push(this.#pages.request(meta.id, 'mask', 0, t.tx, t.ty))
    }
    await Promise.all(loads)
    this.#sync()
    const device = this.engine.device
    const target = this.#createComposite(rect.w, rect.h)
    const uniform = device.createBuffer({ label: 'composite readback', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    const encoder = device.createCommandEncoder({ label: 'readback' })
    this.#compositePass(encoder, target, uniform, rect, rect, 0)
    this.#submit(encoder)
    const out = await readTexture(device, target, { x: 0, y: 0, w: rect.w, h: rect.h }, (e) => this.#submit(e))
    target.destroy()
    uniform.destroy()
    return out
  }
}

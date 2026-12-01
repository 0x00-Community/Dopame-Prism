import type { ProofLut } from '../../model/proofLut.ts'
import { type ColorProfileInfo, DISPLAY_XF_BYTES, type DisplaySpace, displaySpaceFor, displayTransformData, PROOF_BYTES, proofData, type ProofSetup, profileKey } from '../../model/colorProfile.ts'
import { sharpSampling, visibleDocRect } from '../../model/viewXf.ts'
import { perf } from '../../platform/perf.ts'
import type { DisplayBackend, FloatMove, LayerDisplayMeta, PageKind, PageLoader, PrefixCheck, ViewState } from '../../model/display.ts'
import type { Adjustment, FilterPreview, Rect, StrokeStyle } from '../../model/types.ts'
import { atlasBytes, cellOf, LEVELS, levelRect, MISSING, PageAtlas, pinnedBytes, shrinkAtlases, TILE, tilesOf } from './atlas.ts'
import type { BudgetAccount } from './budget.ts'
import { COMPOSITE_PARAMS } from './layout.ts'
import { adjustTable } from '../../model/adjustments.ts'
import { FilterPass, filterPlan, kindPlan } from './filter.ts'
import { union, clipRect, intersect } from '../../model/rect.ts'
import type { GpuEngine } from './device.ts'
import { grayOf, strokeCode, strokeColor, adjustUniform } from './uniforms.ts'
import { copyTexture, diffStats, encodeProbe, logProbe, type Probe, readAtlas, readTexture } from './readback.ts'
import { PageStreamer, toBase } from './pageStreamer.ts'
import { type Smudge, StrokeBuffer } from './strokeBuffer.ts'
import { SHAPE_STRIDE } from '../../paint/dabs.ts'
import { programDepth } from '../../model/layerTree.ts'
import { GROUP_STACK } from './shaders/composite.ts'
import { MAX_BOARDS } from './shaders/display.ts'
import { firstChange, MIN_CUT, prefixCut } from './prefix.ts'
import { nextRegion, type Region } from './region.ts'

export { GpuEngine } from './device.ts'

const META_STRIDE = 240
const BOARD_CODE = 9
const PREFIX_BPP = 16
const PREFIX_MARGIN = 2
const CHECK_WAITS = 120
const CHECK_WAIT_MS = 16
const PREVIEW_LUT = 3 * 4096
const MAX_LEVEL = 4
const BACKGROUND: readonly [number, number, number] = [0x28 / 255, 0x28 / 255, 0x28 / 255]

interface PendingStamp {
  dabs: number[]
  shapes: number[]
  rect: Rect | null
}

const CONFIGURED = new WeakMap<GPUCanvasContext, DisplaySpace>()

interface Metas {
  readonly words: Uint32Array
  readonly active: number
}

interface Span {
  readonly metas?: Metas
  readonly start?: number
  readonly end?: number
  readonly prefix?: boolean
  readonly prefixAt?: Rect
}

interface CompositeStat {
  readonly mode: 'off' | 'none' | 'below' | 'budget' | 'build' | 'hit'
  readonly metas: number
  readonly cut: number
  readonly px: number
  readonly prefixPx: number
  readonly upperPx: number
}

const sameRect = (a: Rect, b: Rect): boolean => a.x === b.x && a.y === b.y && a.w === b.w && a.h === b.h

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
  readonly #strokes: StrokeBuffer
  #lut: GPUBuffer
  #disposed = false
  #layerLuts = new Map<string, number>()
  #selection: GPUTexture
  #selBounds: Rect | null = null
  #metaBuffer: GPUBuffer
  #dabBuffer: GPUBuffer
  #shapeBuffer: GPUBuffer
  #tipBuffer: GPUBuffer
  #dualTipBuffer: GPUBuffer
  #dualTipDim: readonly [number, number] = [0, 0]
  #dualDabBuffer: GPUBuffer
  #dualShapeBuffer: GPUBuffer
  #dualUniform: GPUBuffer
  #placeholderPlane: GPUBuffer
  #placeholderDual: GPUBuffer
  #placeholderColor: GPUBuffer
  #pendingDual: { dabs: number[]; rect: Rect | null } = { dabs: [], rect: null }
  #smudgeIndex = 0
  #merged: GPUTexture | null = null
  #mergedReady: Promise<void> | null = null
  #mergedPlaceholder: GPUTexture
  #tipDim: readonly [number, number] = [0, 0]
  #texBuffer: GPUBuffer
  #tex: readonly [number, number, number, number, number] = [0, 0, 1, 0, 0]
  readonly #stampUniform: GPUBuffer
  readonly #compositeUniform: GPUBuffer
  readonly #bakeUniform: GPUBuffer
  readonly #viewUniform: GPUBuffer
  readonly #colorUniform: GPUBuffer
  #colorKey = ''
  #space: DisplaySpace = 'srgb'
  #order: LayerDisplayMeta[] = []
  #activeId: string | null = null
  #transforms = new Map<string, { inverse: readonly number[]; smooth: boolean }>()
  #strokeStyle: StrokeStyle | null = null
  #adjust: { id: string; adj: Adjustment } | null = null
  readonly #filter: FilterPass
  #strokeRect: Rect | null = null
  #pending: PendingStamp = { dabs: [], shapes: [], rect: null }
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
    this.#strokes = new StrokeBuffer(device, width, height, this.#layers.geometry.tilesX[0]!, this.#layers.geometry.tilesY[0]!)
    this.#metaBuffer = device.createBuffer({ label: 'metas', size: META_STRIDE * 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dabBuffer = device.createBuffer({ label: 'dabs', size: 8 * 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#shapeBuffer = device.createBuffer({ label: 'dab shapes', size: 16 * 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#tipBuffer = device.createBuffer({ label: 'brush tip', size: 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualTipBuffer = device.createBuffer({ label: 'dual tip', size: 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualDabBuffer = device.createBuffer({ label: 'dual dabs', size: 1024, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualShapeBuffer = device.createBuffer({ label: 'dual shapes', size: 4096, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    this.#dualUniform = device.createBuffer({ label: 'dual stamp', size: 112, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#placeholderPlane = device.createBuffer({ label: 'stroke plane placeholder', size: 16, usage: GPUBufferUsage.STORAGE })
    this.#placeholderDual = device.createBuffer({ label: 'dual plane placeholder', size: 16, usage: GPUBufferUsage.STORAGE })
    this.#placeholderColor = device.createBuffer({ label: 'tip colour placeholder', size: 16, usage: GPUBufferUsage.STORAGE })
    this.#mergedPlaceholder = device.createTexture({ label: 'merged placeholder', size: { width: 1, height: 1 }, format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING })
    this.#texBuffer = device.createBuffer({ label: 'brush texture', size: 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    const uniform = (label: string, size: number) => device.createBuffer({ label, size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#stampUniform = uniform('stamp', 112)
    this.#compositeUniform = uniform('composite', COMPOSITE_PARAMS.size)
    this.#prefixUniform = uniform('composite prefix', COMPOSITE_PARAMS.size)
    this.#timer = new PassTimer(device)
    this.#displayTimer = new DisplayTimer(device)
    this.#prefixPlaceholder = device.createTexture({ label: 'prefix placeholder', size: { width: 1, height: 1 }, format: 'rgba32float', usage: GPUTextureUsage.TEXTURE_BINDING })
    this.#bakeUniform = uniform('bake', 96)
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
  }

  get memoryBytes(): number {
    const composite = this.#composite.width * this.#composite.height * 4
    return this.#layers.bytes + this.#masks.bytes + composite + this.#prefixBytes + this.#strokes.buffer.size + this.#selection.width * this.#selection.height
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
      stroke: this.#strokes.pages,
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
    const cloneId = this.#strokeStyle?.cloneId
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
    const s = view.zoom * view.dpr
    const level = Math.max(0, Math.min(MAX_LEVEL, Math.floor(Math.log2(1 / s) + 1e-9)))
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
    this.#stampUniform.destroy()
    this.#compositeUniform.destroy()
    this.#prefixUniform.destroy()
    this.#prefixPlaceholder.destroy()
    this.#timer.destroy()
    this.#displayTimer.destroy()
    this.#dropPrefix()
    this.#bakeUniform.destroy()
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
    this.#strokes.dispose()
    this.#selection.destroy()
    this.#metaBuffer.destroy()
    this.#dabBuffer.destroy()
    this.#shapeBuffer.destroy()
    this.#tipBuffer.destroy()
    this.#texBuffer.destroy()
    this.#dualTipBuffer.destroy()
    this.#dualDabBuffer.destroy()
    this.#dualShapeBuffer.destroy()
    this.#dualUniform.destroy()
    this.#placeholderPlane.destroy()
    this.#placeholderDual.destroy()
    this.#placeholderColor.destroy()
    this.#mergedPlaceholder.destroy()
    this.#merged?.destroy()
  }

  #createSelection(width: number, height: number): GPUTexture {
    return this.engine.device.createTexture({ label: 'selection', size: { width, height }, format: 'r8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST })
  }

  #scratch(rect: Rect, format: 'rgba8unorm' | 'r8unorm'): GPUTexture {
    return this.engine.device.createTexture({ label: `${format} scratch`, size: { width: rect.w, height: rect.h }, format, usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST })
  }

  #resampleClone(encoder: GPUCommandEncoder, from: number, rect: Rect, m: readonly number[], scratches: GPUTexture[], uniforms: GPUBuffer[]): GPUTexture {
    const device = this.engine.device
    const out = device.createTexture({ label: 'clone resample', size: { width: rect.w, height: rect.h }, format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.STORAGE_BINDING })
    scratches.push(out)
    const src = cloneTransformRect(rect, m, this.width, this.height)
    const box = src ?? { x: 0, y: 0, w: 1, h: 1 }
    const tmp = this.#scratch(box, 'rgba8unorm')
    scratches.push(tmp)
    if (src) this.#copyRegion(encoder, this.#layers, from, src, tmp)
    const data = new ArrayBuffer(64)
    new Int32Array(data).set([rect.x, rect.y, rect.w, rect.h, box.x, box.y, src ? box.w : 0, src ? box.h : 0], 0)
    new Float32Array(data).set([m[0]!, m[1]!, m[2]!, m[3]!, m[4]!, m[5]!], 8)
    const uniform = device.createBuffer({ label: 'clone resample', size: 64, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    uniforms.push(uniform)
    device.queue.writeBuffer(uniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'clone resample' })
    pass.setPipeline(this.engine.cloneResamplePipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.cloneResamplePipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: tmp.createView() },
          { binding: 1, resource: out.createView() },
          { binding: 2, resource: { buffer: uniform } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
    pass.end()
    return out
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
    return this.#strokeStyle !== null
  }

  beginStroke(style: StrokeStyle): void {
    this.#pendingBake?.run()
    this.#pendingBake = null
    this.#strokes.dropSmudge()
    if (style.tool === 'smudge') {
      const r = Math.max(style.size / 2, 0.5)
      const d = 2 * (Math.ceil(r) + 1) + 1
      this.#strokes.startSmudge(d)
    }
    this.#strokeStyle = style
    this.#strokeRect = null
    this.#pending = { dabs: [], shapes: [], rect: null }
    this.#tipDim = style.tip ? [style.tip.w, style.tip.h] : [0, 0]
    if (style.tip) {
      const values = Float32Array.from(style.tip.data, (v) => v / 255)
      if (this.#tipBuffer.size < values.byteLength) {
        this.#retired.push(this.#tipBuffer)
        this.#tipBuffer = this.engine.device.createBuffer({ label: 'brush tip', size: values.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.engine.device.queue.writeBuffer(this.#tipBuffer, 0, values)
    }
    this.#pendingDual = { dabs: [], rect: null }
    this.#smudgeIndex = 0
    if (this.#merged) this.#retiredTextures.push(this.#merged)
    this.#merged = null
    this.#mergedReady = style.sampleAll ? this.#snapshotMerged() : null
    const dual = style.dual
    this.#dualTipDim = dual?.tip ? [dual.tip.w, dual.tip.h] : [0, 0]
    if (dual || (style.texture && !style.texture.eachTip)) this.#strokes.useDual()
    if (style.tipColors) this.#strokes.useColors()
    if (dual?.tip) {
      const values = Float32Array.from(dual.tip.data, (v) => v / 255)
      if (this.#dualTipBuffer.size < values.byteLength) {
        this.#retired.push(this.#dualTipBuffer)
        this.#dualTipBuffer = this.engine.device.createBuffer({ label: 'dual tip', size: values.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.engine.device.queue.writeBuffer(this.#dualTipBuffer, 0, values)
    }
    const tex = style.texture
    this.#tex = tex ? [tex.w, tex.h, tex.scale, tex.depth, tex.subtract ? 1 : 0] : [0, 0, 1, 0, 0]
    if (tex) {
      const values = Float32Array.from(tex.data, (v) => v / 255)
      if (this.#texBuffer.size < values.byteLength) {
        this.#retired.push(this.#texBuffer)
        this.#texBuffer = this.engine.device.createBuffer({ label: 'brush texture', size: values.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
      }
      this.engine.device.queue.writeBuffer(this.#texBuffer, 0, values)
    }
  }

  recolorStroke(color: readonly [number, number, number]): void {
    if (this.#strokeStyle) this.#strokeStyle = { ...this.#strokeStyle, color }
  }

  addDualDabs(dabs: readonly number[]): void {
    const dual = this.#strokeStyle?.dual
    if (!dual || dabs.length === 0) return
    const r = Math.max(dual.size / 2, 0.5) * (dual.tip ? 1.4143 : 1)
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = 0; i + 1 < dabs.length; i += 2) {
      const x = dabs[i]!
      const y = dabs[i + 1]!
      this.#pendingDual.dabs.push(x, y)
      x0 = Math.min(x0, x - r)
      y0 = Math.min(y0, y - r)
      x1 = Math.max(x1, x + r)
      y1 = Math.max(y1, y + r)
    }
    let rect = clipRect({ x: x0, y: y0, w: x1 - x0, h: y1 - y0 }, this.width, this.height)
    const clip = this.#strokeStyle?.clip
    if (rect && clip) rect = clipRect(intersect(rect, clip), this.width, this.height)
    if (rect && this.#selBounds) rect = clipRect(intersect(rect, this.#selBounds), this.width, this.height)
    this.#pendingDual.rect = union(this.#pendingDual.rect, rect)
  }

  #encodeDual(encoder: GPUCommandEncoder, stroke: StrokeStyle): void {
    const pending = this.#pendingDual
    this.#pendingDual = { dabs: [], rect: null }
    const dual = stroke.dual
    if (!dual || pending.dabs.length === 0 || !pending.rect) return
    const device = this.engine.device
    const rect = pending.rect
    this.#strokes.ensure(encoder, rect, (b) => this.#retired.push(b))
    const acc = this.#strokes.acc
    const plane = this.#strokes.dual
    if (!acc || !plane) return
    const count = pending.dabs.length / 2
    const bytes = pending.dabs.length * 4
    if (this.#dualDabBuffer.size < bytes) {
      this.#retired.push(this.#dualDabBuffer)
      this.#dualDabBuffer = device.createBuffer({ label: 'dual dabs', size: Math.max(bytes, this.#dualDabBuffer.size * 2), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    device.queue.writeBuffer(this.#dualDabBuffer, 0, new Float32Array(pending.dabs))
    const shapeBytes = count * 32
    if (this.#dualShapeBuffer.size < shapeBytes) {
      this.#retired.push(this.#dualShapeBuffer)
      this.#dualShapeBuffer = device.createBuffer({ label: 'dual shapes', size: Math.max(shapeBytes, this.#dualShapeBuffer.size * 2), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    const shapes = new Float32Array(count * 8)
    for (let k = 0; k < count; k++) shapes.set([1, 1, 0, 1], k * 8)
    device.queue.writeBuffer(this.#dualShapeBuffer, 0, shapes)
    const r = Math.max(dual.size / 2, 0.5)
    const inner = Math.min(dual.hardness, Math.max(0, 1 - 1 / r))
    const clip = stroke.clip ?? { x: 0, y: 0, w: this.width, h: this.height }
    const data = new ArrayBuffer(112)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i = new Int32Array(data)
    u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, count], 0)
    f[7] = r
    f[8] = inner
    f[9] = 1
    i.set([Math.floor(clip.x), Math.floor(clip.y), Math.ceil(clip.x + clip.w), Math.ceil(clip.y + clip.h)], 10)
    f[14] = dual.hardness
    f.set([1, 0, 1, 1], 16)
    u.set(this.#dualTipDim, 20)
    const whole = stroke.texture && !stroke.texture.eachTip
    u.set(whole ? [this.#tex[0], this.#tex[1]] : [0, 0], 22)
    f[24] = whole ? this.#tex[2] : 1
    f[25] = whole ? this.#tex[3] : 0
    u[26] = whole ? this.#tex[4] : 0
    u[27] = 4 | 8 | (dual.mode << 8) | (whole ? 64 : 0)
    device.queue.writeBuffer(this.#dualUniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'dual stamp' })
    pass.setPipeline(this.engine.stampPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.stampPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: { buffer: this.#strokes.buffer } },
          { binding: 1, resource: { buffer: this.#dualDabBuffer, size: bytes } },
          { binding: 2, resource: { buffer: this.#dualUniform } },
          { binding: 3, resource: { buffer: this.#strokes.table } },
          { binding: 4, resource: { buffer: this.#dualShapeBuffer, size: shapeBytes } },
          { binding: 5, resource: { buffer: this.#dualTipBuffer } },
          { binding: 6, resource: { buffer: this.#texBuffer } },
          { binding: 7, resource: { buffer: acc } },
          { binding: 8, resource: { buffer: plane } },
          { binding: 9, resource: { buffer: this.#strokes.color ?? this.#placeholderColor } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
    pass.end()
    this.#strokeRect = union(this.#strokeRect, rect)
    this.#markLayer(rect, this.#activeId)
  }

  addDabs(dabs: readonly number[], shapes?: readonly number[], colors?: readonly number[]): void {
    const stroke = this.#strokeStyle
    if (!stroke || dabs.length === 0) return
    const r = Math.max(stroke.size / 2, 0.5) * (stroke.tip ? 1.4143 : 1)
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = 0; i < dabs.length; i += 2) {
      const x = dabs[i]!
      const y = dabs[i + 1]!
      this.#pending.dabs.push(x, y)
      const k = (i / 2) * SHAPE_STRIDE
      const c = (i / 2) * 3
      const tr = colors ? colors[c]! : 0
      const tg = colors ? colors[c + 1]! : 0
      const tb = colors ? colors[c + 2]! : 0
      if (shapes) this.#pending.shapes.push(shapes[k]!, shapes[k + 1]!, shapes[k + 2]!, shapes[k + 3]!, 1 - shapes[k + 4]!, tr, tg, tb)
      else this.#pending.shapes.push(1, 1, 0, 1, 0, tr, tg, tb)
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

  #sync(): void {
    this.#layers.sync()
    this.#masks.sync()
    this.#strokes.sync()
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
    if (this.#mergedReady) await this.#mergedReady
    const flush = this.engine.device.createCommandEncoder({ label: 'stroke flush' })
    this.#encodeStamps(flush)
    this.#submit(flush)
    if (this.#strokes.smudge) {
      for (let guard = 0; guard < 64 && this.#strokes.smudge.wait && this.#pending.dabs.length > 0; guard++) {
        await this.#strokes.smudge.wait
        const more = this.engine.device.createCommandEncoder({ label: 'smudge flush' })
        this.#encodeStamps(more)
        this.#submit(more)
      }
      const done = this.#strokeRect
      this.#strokes.dropSmudge()
      this.#strokes.reset()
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
    if (rect && id) await this.#pages.resident(stroke.target === 'mask' ? 'mask' : 'pixels', id, rect)
    const source =
      rect && id
        ? (focusHalo(stroke, rect, this.width, this.height) ??
          (stroke.cloneTransform ? cloneTransformRect(rect, stroke.cloneTransform, this.width, this.height) : stroke.cloneOffset ? cloneSourceRect(rect, stroke.cloneOffset, this.width, this.height) : null))
        : null
    if (source && id) await this.#pages.resident('pixels', stroke.cloneId ?? id, source)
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
      this.#masks.assertPrivate(slot, rect)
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
                { binding: 1, resource: { buffer: this.#strokes.buffer } },
                { binding: 2, resource: { buffer: uniform, offset: i * 256, size: 64 } },
                { binding: 3, resource: this.#selection.createView() },
                { binding: 4, resource: { buffer: this.#strokes.table } },
              ],
            }),
          )
          pass.setScissorRect(c.x + (t.rect.x - t.tx * TILE), c.y + (t.rect.y - t.ty * TILE), t.rect.w, t.rect.h)
          pass.draw(3)
        }
        pass.end()
      }
      this.#downsample(encoder, 'mask', slot, rect)
      this.#markLayer(rect, id)
    } else if (rect && slot !== undefined) {
      this.#layers.ensure(slot, rect, this.width, this.height)
      this.#layers.assertPrivate(slot, rect)
      const scratch = this.#scratch(rect, 'rgba8unorm')
      scratches.push(scratch)
      this.#copyRegion(encoder, this.#layers, slot, rect, scratch)
      let clone = scratch
      let color = strokeColor(stroke)
      const halo = focusHalo(stroke, rect, this.width, this.height)
      if (halo) {
        this.#layers.ensure(slot, halo, this.width, this.height)
        clone = this.#scratch(halo, 'rgba8unorm')
        scratches.push(clone)
        if (stroke.sampleAll && this.#merged) {
          encoder.copyTextureToTexture({ texture: this.#merged, origin: { x: halo.x, y: halo.y } }, { texture: clone }, { width: halo.w, height: halo.h })
        } else {
          this.#copyRegion(encoder, this.#layers, slot, halo, clone)
        }
        color = [rect.x - halo.x, rect.y - halo.y, halo.w, halo.h]
      } else if (stroke.cloneTransform) {
        const from = stroke.cloneId ? this.slotOf(stroke.cloneId) : slot
        clone = this.#resampleClone(encoder, from, rect, stroke.cloneTransform, scratches, uniforms)
      } else if (stroke.cloneOffset) {
        clone = this.#scratch(rect, 'rgba8unorm')
        scratches.push(clone)
        const [dx, dy] = stroke.cloneOffset
        const from = stroke.cloneId ? this.slotOf(stroke.cloneId) : slot
        this.#copyRegion(encoder, this.#layers, from, { x: rect.x - dx, y: rect.y - dy, w: rect.w, h: rect.h }, clone)
      }
      const data = new ArrayBuffer(96)
      const u = new Uint32Array(data)
      const f = new Float32Array(data)
      const i32 = new Int32Array(data)
      u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, strokeCode(stroke)], 0)
      f[7] = stroke.opacity
      f.set(color, 8)
      u.set([this.#selBounds ? 1 : 0, slot, stroke.tipColors ? 1 : 0, stroke.paintMode ?? 0], 12)
      i32.set(this.#selRect(), 16)
      u[20] = stroke.wet ? 1 : 0
      device.queue.writeBuffer(this.#bakeUniform, 0, data)
      const pass = encoder.beginComputePass({ label: 'bake' })
      pass.setPipeline(this.engine.bakePipeline)
      pass.setBindGroup(
        0,
        device.createBindGroup({
          layout: this.engine.bakePipeline.getBindGroupLayout(0),
          entries: [
            { binding: 0, resource: scratch.createView() },
            { binding: 1, resource: { buffer: this.#strokes.buffer } },
            { binding: 2, resource: this.#layers.texture.createView({ dimension: '2d-array' }) },
            { binding: 3, resource: { buffer: this.#bakeUniform } },
            { binding: 4, resource: this.#selection.createView() },
            { binding: 5, resource: { buffer: this.#layers.table } },
            { binding: 6, resource: { buffer: this.#strokes.table } },
            { binding: 7, resource: { buffer: this.#levels } },
            { binding: 8, resource: clone.createView() },
            { binding: 9, resource: { buffer: this.#strokes.color ?? this.#placeholderColor } },
          ],
        }),
      )
      pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
      pass.end()
      this.#downsample(encoder, 'pixels', slot, rect)
      this.#markLayer(rect, id)
    }
    this.#submit(encoder)
    for (const t of scratches) t.destroy()
    for (const b of uniforms) b.destroy()
    this.#strokes.reset()
    this.#strokeStyle = null
    this.#strokeRect = null
    return rect
  }

  #retiredTextures: GPUTexture[] = []

  async #snapshotMerged(): Promise<void> {
    const rect = { x: 0, y: 0, w: this.width, h: this.height }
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
    const uniform = device.createBuffer({ label: 'merged snapshot', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    const encoder = device.createCommandEncoder({ label: 'merged snapshot' })
    const stroke = this.#strokeStyle
    this.#strokeStyle = null
    this.#compositePass(encoder, target, uniform, rect, rect, 0)
    this.#strokeStyle = stroke
    this.#submit(encoder)
    this.#retired.push(uniform)
    this.#merged = target
    if (this.#strokeRect) this.#markLayer(this.#strokeRect, this.#activeId)
  }

  #encodeSmudge(encoder: GPUCommandEncoder, stroke: StrokeStyle, smudge: Smudge): void {
    if (stroke.sampleAll && !this.#merged) return
    const pending = this.#pending
    this.#pending = { dabs: [], shapes: [], rect: null }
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
      f32.set([cx, cy, r, inner, dabFlow, stroke.opacity], 8)
      u32.set([this.#selBounds ? 1 : 0, slot], 14)
      f32.set([stroke.color[0] / 255, stroke.color[1] / 255, stroke.color[2] / 255, 1], 16)
      i32.set(sel, 20)
      u32[24] = stroke.finger ? 1 : 0
    }
    let rect: Rect | null = null
    let k = 0
    let dabFlow = stroke.flow
    const load = stroke.mixerLoad
    for (let i = 0; i < count; i++) {
      const cx = pending.dabs[i * 2]!
      const cy = pending.dabs[i * 2 + 1]!
      const ox = Math.floor(cx) - R
      const oy = Math.floor(cy) - R
      const box = intersect({ x: ox, y: oy, w: smudge.d, h: smudge.d }, region)
      const empty = box.w <= 0 || box.h <= 0
      if (empty && smudge.started) {
        this.#smudgeIndex++
        continue
      }
      if (!empty && this.#layers.ensure(slot, box, this.width, this.height).length > 0) {
        this.#pending = { dabs: pending.dabs.slice(i * 2), shapes: pending.shapes.slice(i * 8), rect: pending.rect }
        if (!smudge.wait && this.#activeId) {
          let need = box
          for (let j = i + 1; j < count; j++) {
            const b = { x: Math.floor(pending.dabs[j * 2]!) - R, y: Math.floor(pending.dabs[j * 2 + 1]!) - R, w: smudge.d, h: smudge.d }
            const part = intersect(b, region)
            if (part.w > 0 && part.h > 0) need = union(need, part) ?? need
          }
          smudge.wait = this.#pages.resident('pixels', this.#activeId, need).finally(() => {
            smudge.wait = null
            this.#markLayer(need, this.#activeId)
          })
        }
        break
      }
      if (!empty) this.#layers.assertPrivate(slot, box)
      dabFlow = load !== undefined && load < 1 ? Math.fround(stroke.flow * Math.exp((-(1 - load) * this.#smudgeIndex) / 80)) : stroke.flow
      this.#smudgeIndex++
      const scratch = this.#scratch(empty ? { x: 0, y: 0, w: 1, h: 1 } : box, 'rgba8unorm')
      this.#retiredTextures.push(scratch)
      if (!empty) {
        if (stroke.sampleAll && this.#merged) {
          encoder.copyTextureToTexture({ texture: this.#merged, origin: { x: box.x, y: box.y } }, { texture: scratch }, { width: box.w, height: box.h })
        } else {
          this.#copyRegion(encoder, this.#layers, slot, box, scratch)
        }
      }
      if (!smudge.started) {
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
    this.#markLayer(rect, this.#activeId)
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
    const smudge = this.#strokes.smudge
    if (stroke && smudge) {
      this.#encodeSmudge(encoder, stroke, smudge)
      return
    }
    if (stroke) this.#encodeDual(encoder, stroke)
    const pending = this.#pending
    if (!stroke || pending.dabs.length === 0 || !pending.rect) {
      this.#pending = { dabs: [], shapes: [], rect: null }
      return
    }
    const device = this.engine.device
    const rect = pending.rect
    this.#strokes.ensure(encoder, rect, (b) => this.#retired.push(b))
    const count = pending.dabs.length / 2
    const bytes = pending.dabs.length * 4
    if (this.#dabBuffer.size < bytes) {
      this.#retired.push(this.#dabBuffer)
      this.#dabBuffer = device.createBuffer({ label: 'dabs', size: Math.max(bytes, this.#dabBuffer.size * 2), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    device.queue.writeBuffer(this.#dabBuffer, 0, new Float32Array(pending.dabs))
    const shapeBytes = count * 32
    if (this.#shapeBuffer.size < shapeBytes) {
      this.#retired.push(this.#shapeBuffer)
      const size = Math.max(shapeBytes, this.#shapeBuffer.size * 2)
      this.#shapeBuffer = device.createBuffer({ label: 'dab shapes', size, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
    }
    device.queue.writeBuffer(this.#shapeBuffer, 0, new Float32Array(pending.shapes))
    const r = Math.max(stroke.size / 2, 0.5)
    const inner = Math.min(stroke.hardness, Math.max(0, 1 - 1 / r))
    const clip = stroke.clip ?? { x: 0, y: 0, w: this.width, h: this.height }
    const data = new ArrayBuffer(112)
    const u = new Uint32Array(data)
    const f = new Float32Array(data)
    const i = new Int32Array(data)
    u.set([rect.x, rect.y, rect.w, rect.h, this.width, this.height, count], 0)
    f[7] = r
    f[8] = inner
    f[9] = stroke.flow
    i.set([Math.floor(clip.x), Math.floor(clip.y), Math.ceil(clip.x + clip.w), Math.ceil(clip.y + clip.h)], 10)
    f[14] = stroke.hardness
    const roundness = stroke.roundness ?? 1
    const angle = ((stroke.angle ?? 0) * Math.PI) / 180
    f.set([Math.fround(Math.cos(Math.fround(angle))), Math.fround(Math.sin(Math.fround(angle))), 1 / roundness, roundness < 1 ? 0 : 1], 16)
    u.set(this.#tipDim, 20)
    u.set([this.#tex[0], this.#tex[1]], 22)
    f[24] = this.#tex[2]
    f[25] = this.#tex[3]
    u[26] = this.#tex[4]
    u[27] = (stroke.noise ? 2 : 0) | (stroke.dual ? 4 | (stroke.dual.mode << 8) : 0) | (stroke.tipColors ? 32 : 0) | (stroke.texture && !stroke.texture.eachTip ? 64 : 0)
    device.queue.writeBuffer(this.#stampUniform, 0, data)
    const pass = encoder.beginComputePass({ label: 'stamp' })
    pass.setPipeline(this.engine.stampPipeline)
    pass.setBindGroup(
      0,
      device.createBindGroup({
        layout: this.engine.stampPipeline.getBindGroupLayout(0),
        entries: [
          { binding: 0, resource: { buffer: this.#strokes.buffer } },
          { binding: 1, resource: { buffer: this.#dabBuffer, size: bytes } },
          { binding: 2, resource: { buffer: this.#stampUniform } },
          { binding: 3, resource: { buffer: this.#strokes.table } },
          { binding: 4, resource: { buffer: this.#shapeBuffer, size: shapeBytes } },
          { binding: 5, resource: { buffer: this.#tipBuffer } },
          { binding: 6, resource: { buffer: this.#texBuffer } },
          { binding: 7, resource: { buffer: this.#strokes.acc ?? this.#placeholderPlane } },
          { binding: 8, resource: { buffer: this.#strokes.dual ?? this.#placeholderDual } },
          { binding: 9, resource: { buffer: this.#strokes.color ?? this.#placeholderColor } },
        ],
      }),
    )
    pass.dispatchWorkgroups(Math.ceil(rect.w / 8), Math.ceil(rect.h / 8))
    pass.end()
    this.#strokeRect = union(this.#strokeRect, rect)
    this.#markLayer(rect, this.#activeId)
    this.#pending = { dabs: [], shapes: [], rect: null }
  }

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
    const stroke = this.#strokeStyle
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
    if (stroke?.tipColors && this.#strokes.color) p.set('tipColors', 1)
    if (stroke?.paintMode) p.set('strokeMode', stroke.paintMode)
    if (stroke?.wet) p.set('strokeWet', 1)
    if (stroke?.sampleAll && this.#merged) p.set('sampleAll', 1)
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
          { binding: 2, resource: { buffer: this.#strokes.buffer } },
          { binding: 3, resource: target.createView() },
          { binding: 4, resource: { buffer: uniform } },
          { binding: 5, resource: this.#selection.createView() },
          { binding: 6, resource: this.#masks.texture.createView({ dimension: '2d-array' }) },
          { binding: 7, resource: { buffer: this.#lut } },
          { binding: 8, resource: { buffer: this.#layers.table } },
          { binding: 9, resource: { buffer: this.#masks.table } },
          { binding: 10, resource: { buffer: this.#strokes.table } },
          { binding: 12, resource: this.#layers.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 13, resource: this.#masks.levelTexture.createView({ dimension: '2d-array' }) },
          { binding: 14, resource: { buffer: this.#levels } },
          { binding: 15, resource: this.#filter.texture.createView() },
          { binding: 16, resource: { buffer: this.#strokes.color ?? this.#placeholderColor } },
          { binding: 17, resource: (this.#merged ?? this.#mergedPlaceholder).createView() },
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
    this.#encodeStamps(encoder)
    this.#updateRegion(view, canvas.width, canvas.height)
    this.#residency()
    const timing = perf.logging ? this.#timer.begin() : null
    const stat = this.#encodeComposite(encoder)
    const verify = this.engine.prefixVerify && stat && (stat.mode === 'hit' || stat.mode === 'build') ? this.#encodeVerify(encoder, stat) : null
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
    const probe = this.#encodeProbe(encoder)
    if (timing && stat) this.#timer.resolve(encoder)
    this.#submit(encoder)
    perf.sample('gpu:encode', performance.now() - t0)
    if (timing && stat) this.#timer.report(stat, this.#region?.level ?? 0)
    else if (timing) this.#timer.cancel()
    this.#displayTimer.report({ w: canvas.width, h: canvas.height, proof: this.#proofLut && this.#lutBuffer ? this.#proofLut.size : 0, mode: this.#proof ?? 'off', warn: this.#gamutWarn })
    if (probe) void logProbe(probe)
    if (verify) void verify()
  }

  #verified = 0
  #mismatched = 0
  #worst: unknown = null

  #encodeVerify(encoder: GPUCommandEncoder, stat: CompositeStat): (() => Promise<void>) | null {
    const region = this.#region
    if (!region) return null
    const view = this.#prefixView(region)
    if (view.w <= 0 || view.h <= 0) return null
    const device = this.engine.device
    const frame = this.#frame
    const missing = this.#missingIn(view, region.level, this.#cut)
    const shown = copyTexture(device, encoder, this.#composite, { x: view.x - region.x, y: view.y - region.y, w: view.w, h: view.h }, 4)
    const target = this.#createComposite(view.w, view.h)
    const uniform = device.createBuffer({ label: 'prefix verify', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#compositePass(encoder, target, uniform, view, view, region.level)
    const fresh = copyTexture(device, encoder, target, { x: 0, y: 0, w: view.w, h: view.h }, 4)
    this.#retiredTextures.push(target)
    this.#retired.push(uniform)
    return async () => {
      const [a, b] = await Promise.all([shown(), fresh()])
      const d = diffStats(a, b, view, 1)
      this.#verified++
      if (d.count === 0) return
      this.#mismatched++
      const report = { frame, mode: stat.mode, cut: stat.cut, prefixPx: stat.prefixPx, px: stat.px, level: region.level, rect: view, maxDiff: d.max, differing: d.count, box: d.box, missing }
      if (!this.#worst || d.max > ((this.#worst as { maxDiff: number }).maxDiff ?? 0)) this.#worst = report
      console.log(`[prefix-verify] ${JSON.stringify(report)}`)
    }
  }

  #probeFrame = 0

  #encodeProbe(encoder: GPUCommandEncoder): Probe | null {
    const at = this.engine.probe
    const region = this.#region
    if (!at || !region) return null
    const buffer = encodeProbe(this.engine.device, encoder, this.#composite, region, at)
    return buffer ? { buffer, frame: ++this.#probeFrame, filter: this.#filter.on } : null
  }

  async checkPrefix(): Promise<PrefixCheck | null> {
    for (let i = 0; i < CHECK_WAITS && this.#dirty !== null && !this.#disposed; i++) await new Promise((r) => setTimeout(r, CHECK_WAIT_MS))
    const region = this.#region
    if (!region || this.#disposed) return null
    const view = this.#prefixView(region)
    if (view.w <= 0 || view.h <= 0) return null
    const device = this.engine.device
    const pending = this.#dirty !== null
    const evicted = this.#layers.evictions + this.#masks.evictions - this.#evictions
    const at = this.#prefixAt
    const cached = at !== null && this.#prefixMetas !== null
    const missing = this.#missingIn(view, region.level, this.#order.length)
    const uniforms: GPUBuffer[] = []
    const uniform = () => {
      const u = device.createBuffer({ label: 'prefix check', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
      uniforms.push(u)
      return u
    }
    const textures: GPUTexture[] = []
    const encoder = device.createCommandEncoder({ label: 'prefix check' })
    const shown = copyTexture(device, encoder, this.#composite, { x: view.x - region.x, y: view.y - region.y, w: view.w, h: view.h }, 4)
    const target = this.#createComposite(view.w, view.h)
    textures.push(target)
    const metas = this.#writeMetas()
    this.#compositePass(encoder, target, uniform(), view, view, region.level, { metas })
    const fresh = copyTexture(device, encoder, target, { x: 0, y: 0, w: view.w, h: view.h }, 4)
    let prefix: { held: () => Promise<Uint8Array>; rebuilt: () => Promise<Uint8Array> } | null = null
    if (cached && at && this.#prefix && sameRect(at.rect, view) && at.level === region.level) {
      const again = device.createTexture({ label: 'prefix check', size: { width: view.w, height: view.h }, format: 'rgba32float', usage: GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.COPY_SRC })
      textures.push(again)
      this.#compositePass(encoder, again, uniform(), view, view, region.level, { metas, end: at.cut, prefix: true })
      prefix = {
        held: copyTexture(device, encoder, this.#prefix, { x: 0, y: 0, w: view.w, h: view.h }, 16),
        rebuilt: copyTexture(device, encoder, again, { x: 0, y: 0, w: view.w, h: view.h }, 16),
      }
    }
    this.#submit(encoder)
    const [a, b] = await Promise.all([shown(), fresh()])
    const held = prefix ? new Float32Array((await prefix.held()).buffer) : null
    const rebuilt = prefix ? new Float32Array((await prefix.rebuilt()).buffer) : null
    for (const t of textures) t.destroy()
    for (const u of uniforms) u.destroy()
    const top = diffStats(a, b, view, 1)
    const below = held && rebuilt ? diffStats(held, rebuilt, view, 255) : null
    return {
      cut: at?.cut ?? 0,
      metas: this.#order.length,
      level: region.level,
      rect: view,
      cached,
      pending,
      pixels: view.w * view.h,
      maxDiff: top.max,
      differing: top.count,
      box: top.box,
      evicted,
      missing,
      ...(below ? { prefixDiff: below.max, prefixDiffering: below.count, prefixBox: below.box } : {}),
      ...(this.engine.prefixVerify ? this.#takeVerify() : {}),
    }
  }

  #takeVerify(): { verified: number; mismatched: number; worst: unknown } {
    const out = { verified: this.#verified, mismatched: this.#mismatched, worst: this.#worst }
    this.#verified = 0
    this.#mismatched = 0
    this.#worst = null
    return out
  }

  #missingIn(rect: Rect, level: number, end: number): number {
    let missing = 0
    const base = toBase(rect, level)
    for (const meta of this.#order.slice(0, end)) {
      if (!meta.visible) continue
      const slot = this.#slots.get(meta.id)
      if (slot === undefined) continue
      const r = levelRect(base, level)
      for (const atlas of [(meta.op ?? 'layer') === 'layer' ? this.#layers : null, meta.mask ? this.#masks : null]) {
        if (!atlas) continue
        const g = atlas.geometry
        for (const t of tilesOf(r, g.width[level]!, g.height[level]!)) if (atlas.entry(slot, level, t.tx, t.ty) === MISSING) missing++
      }
    }
    return missing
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

function focusHalo(stroke: StrokeStyle, rect: Rect, width: number, height: number): Rect | null {
  if (stroke.tool !== 'blur' && stroke.tool !== 'sharpen') return null
  return intersect({ x: rect.x - 2, y: rect.y - 2, w: rect.w + 4, h: rect.h + 4 }, { x: 0, y: 0, w: width, h: height })
}

function cloneTransformRect(rect: Rect, m: readonly number[], width: number, height: number): Rect | null {
  const xs: number[] = []
  const ys: number[] = []
  for (const [cx, cy] of [
    [rect.x, rect.y],
    [rect.x + rect.w, rect.y],
    [rect.x, rect.y + rect.h],
    [rect.x + rect.w, rect.y + rect.h],
  ] as const) {
    xs.push(m[0]! * cx + m[2]! * cy + m[4]!)
    ys.push(m[1]! * cx + m[3]! * cy + m[5]!)
  }
  const x0 = Math.floor(Math.min(...xs)) - 2
  const y0 = Math.floor(Math.min(...ys)) - 2
  const r = intersect({ x: x0, y: y0, w: Math.ceil(Math.max(...xs)) + 2 - x0, h: Math.ceil(Math.max(...ys)) + 2 - y0 }, { x: 0, y: 0, w: width, h: height })
  return r.w > 0 && r.h > 0 ? r : null
}

function cloneSourceRect(rect: Rect, offset: readonly [number, number], width: number, height: number): Rect | null {
  const r = intersect({ x: rect.x - offset[0], y: rect.y - offset[1], w: rect.w, h: rect.h }, { x: 0, y: 0, w: width, h: height })
  return r.w > 0 && r.h > 0 ? r : null
}

const TIMED_PASSES = 4

class DisplayTimer {
  readonly #set: GPUQuerySet | null
  readonly #resolve: GPUBuffer | null
  readonly #read: GPUBuffer | null
  #armed = false
  #busy = false

  constructor(device: GPUDevice) {
    const on = device.features.has('timestamp-query')
    this.#set = on ? device.createQuerySet({ type: 'timestamp', count: 2 }) : null
    this.#resolve = on ? device.createBuffer({ label: 'display time', size: 16, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC }) : null
    this.#read = on ? device.createBuffer({ label: 'display time read', size: 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }) : null
  }

  writes(): { timestampWrites?: GPURenderPassTimestampWrites } {
    this.#armed = perf.logging && this.#set !== null && !this.#busy
    return this.#armed && this.#set ? { timestampWrites: { querySet: this.#set, beginningOfPassWriteIndex: 0, endOfPassWriteIndex: 1 } } : {}
  }

  resolve(encoder: GPUCommandEncoder): void {
    if (!this.#armed || !this.#set || !this.#resolve || !this.#read) return
    encoder.resolveQuerySet(this.#set, 0, 2, this.#resolve, 0)
    encoder.copyBufferToBuffer(this.#resolve, 0, this.#read, 0, 16)
  }

  report(detail: Record<string, unknown>): void {
    const read = this.#read
    if (!this.#armed || !read) return
    this.#armed = false
    this.#busy = true
    void read
      .mapAsync(GPUMapMode.READ, 0, 16)
      .then(() => {
        const t = new BigUint64Array(read.getMappedRange(0, 16).slice(0))
        read.unmap()
        perf.span('gpu', 'display', Number(t[1]! - t[0]!) / 1e6, { ...detail, clock: 'timestamp' })
      })
      .catch(() => undefined)
      .finally(() => {
        this.#busy = false
      })
  }

  destroy(): void {
    this.#set?.destroy()
    this.#resolve?.destroy()
    this.#read?.destroy()
  }
}

class PassTimer {
  readonly #device: GPUDevice
  readonly #set: GPUQuerySet | null
  readonly #resolve: GPUBuffer | null
  readonly #read: GPUBuffer | null
  #busy = false
  #armed = false
  #next = 0

  constructor(device: GPUDevice) {
    this.#device = device
    const on = device.features.has('timestamp-query')
    this.#set = on ? device.createQuerySet({ type: 'timestamp', count: TIMED_PASSES * 2 }) : null
    this.#resolve = on ? device.createBuffer({ label: 'pass times', size: TIMED_PASSES * 16, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC }) : null
    this.#read = on ? device.createBuffer({ label: 'pass times read', size: TIMED_PASSES * 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST }) : null
  }

  begin(): boolean {
    this.#armed = !this.#busy
    this.#next = 0
    return true
  }

  writes(): { timestampWrites?: GPUComputePassTimestampWrites } {
    if (!this.#armed || !this.#set || this.#next >= TIMED_PASSES) return {}
    const at = this.#next++
    return { timestampWrites: { querySet: this.#set, beginningOfPassWriteIndex: at * 2, endOfPassWriteIndex: at * 2 + 1 } }
  }

  resolve(encoder: GPUCommandEncoder): void {
    if (!this.#armed || !this.#set || !this.#resolve || !this.#read || this.#next === 0) return
    encoder.resolveQuerySet(this.#set, 0, this.#next * 2, this.#resolve, 0)
    encoder.copyBufferToBuffer(this.#resolve, 0, this.#read, 0, this.#next * 16)
  }

  cancel(): void {
    this.#armed = false
  }

  report(stat: CompositeStat, level: number): void {
    const passes = this.#next
    const t0 = performance.now()
    const detail = { ...stat, level, passes }
    if (!this.#armed || !this.#read || passes === 0) {
      void this.#device.queue.onSubmittedWorkDone().then(() => perf.span('gpu', 'composite', performance.now() - t0, { ...detail, clock: 'queue' }))
      return
    }
    this.#armed = false
    this.#busy = true
    const read = this.#read
    void read
      .mapAsync(GPUMapMode.READ, 0, passes * 16)
      .then(() => {
        const t = new BigUint64Array(read.getMappedRange(0, passes * 16).slice(0))
        read.unmap()
        const ms: number[] = []
        for (let i = 0; i < passes; i++) ms.push(Number(t[i * 2 + 1]! - t[i * 2]!) / 1e6)
        perf.span('gpu', 'composite', ms.reduce((a, b) => a + b, 0), { ...detail, clock: 'timestamp', pass: ms.map((v) => +v.toFixed(3)) })
      })
      .catch(() => undefined)
      .finally(() => {
        this.#busy = false
      })
  }

  destroy(): void {
    this.#set?.destroy()
    this.#resolve?.destroy()
    this.#read?.destroy()
  }
}

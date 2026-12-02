import { type LayerDisplayMeta, type PageKind, type PageLoader, TILE } from '../../model/display.ts'
import { intersect, union } from '../../model/rect.ts'
import type { Rect } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'
import { LEVELS, levelRect, tilesOf } from './atlasGeometry.ts'
import type { GpuEngine } from './device.ts'
import { type FilterPass, filterPlan, kindPlan } from './filter.ts'
import { PageStreamer, toBase } from './pageStreamer.ts'
import type { Region } from './region.ts'

export interface ResidencyHost {
  readonly engine: GpuEngine
  readonly layers: PageAtlas
  readonly masks: PageAtlas
  readonly levels: GPUBuffer
  region(): Region | null
  visible(): Rect
  displayLevel(): number
  order(): readonly LayerDisplayMeta[]
  slot(id: string): number | undefined
  slotOf(id: string): number
  transformed(id: string): boolean
  cloneId(): string | undefined
  filterTarget(): FilterPass['target']
  markLayer(rect: Rect, id: string): void
  isAbove(id: string): boolean
  addBelow(rect: Rect): void
  submit(encoder: GPUCommandEncoder): void
  retire(buffer: GPUBuffer): void
}

export class Residency {
  readonly #host: ResidencyHost
  readonly #width: number
  readonly #height: number
  readonly #layers: PageAtlas
  readonly #masks: PageAtlas
  readonly pages: PageStreamer
  #frame = 1

  constructor(width: number, height: number, host: ResidencyHost) {
    this.#host = host
    this.#width = width
    this.#height = height
    this.#layers = host.layers
    this.#masks = host.masks
    this.pages = new PageStreamer({
      atlas: (kind) => this.atlas(kind),
      slot: (id) => host.slot(id),
      slotOf: (id) => host.slotOf(id),
      markDirty: (rect, id) => host.markLayer(rect, id),
      usage: () => {
        const shared = this.#layers.sharedPages
        const maskShared = this.#masks.sharedPages
        return {
          base: this.#layers.pagesInUse,
          levels: this.#layers.levelPagesInUse,
          maskBase: this.#masks.pagesInUse,
          shared: shared.pages + maskShared.pages,
          sharedRefs: shared.refs + maskShared.refs,
          gpuBytes: host.engine.memory.used,
        }
      },
      focus: () => {
        const r = host.region()
        if (!r) return null
        const v = host.visible()
        const n = 2 ** r.level
        return { x: (v.x + v.w / 2) * n, y: (v.y + v.h / 2) * n, level: r.level }
      },
      frame: () => this.#frame,
      delay: () => {
        const d = host.engine.pageDelay
        return d ? d[0] + Math.random() * (d[1] - d[0]) : 0
      },
    })
  }

  get frame(): number {
    return this.#frame
  }

  get levelPages(): { layers: number; masks: number; inflight: number } {
    return { layers: this.#layers.levelPagesInUse, masks: this.#masks.levelPagesInUse, inflight: this.pages.inflight }
  }

  setLoader(loader: PageLoader, onLoaded: () => void): void {
    this.pages.setLoader(loader, onLoaded)
  }

  atlas(kind: PageKind): PageAtlas {
    return kind === 'mask' ? this.#masks : this.#layers
  }

  touch(): void {
    const host = this.#host
    const region = host.region()
    if (!region) return
    this.#frame++
    this.#layers.frame = this.#frame
    this.#masks.frame = this.#frame
    const rect = host.visible()
    const cloneId = host.cloneId()
    if (cloneId) {
      for (const t of this.#layers.touch(host.slotOf(cloneId), region.level, rect)) void this.pages.request(cloneId, 'pixels', region.level, t.tx, t.ty, true)
    }
    for (const meta of host.order()) {
      const op = meta.op ?? 'layer'
      if (!meta.visible || (op !== 'layer' && op !== 'adjust' && op !== 'quickmask' && !(op === 'end' && meta.mask))) continue
      const slot = host.slot(meta.id)
      if (slot === undefined) continue
      const transformed = host.transformed(meta.id)
      const want = transformed ? { x: 0, y: 0, w: this.#layers.geometry.width[region.level]!, h: this.#layers.geometry.height[region.level]! } : rect
      if (op === 'layer') {
        for (const t of this.#layers.touch(slot, region.level, want)) void this.pages.request(meta.id, 'pixels', region.level, t.tx, t.ty, true)
        this.#layers.touch(slot, LEVELS - 1, levelRect(toBase(want, region.level), LEVELS - 1))
      }
      const filter = host.filterTarget()
      if (op === 'layer' && filter?.id === meta.id) {
        const plan = kindPlan(filter.params, region.level) ?? filterPlan(filter.params.radius, region.level)
        const margin = plan.taps * 2 ** (plan.level - region.level)
        const around = { x: want.x - margin, y: want.y - margin, w: want.w + 2 * margin, h: want.h + 2 * margin }
        const source = filter.params.kind === 'warp' && filter.params.box ? filter.params.box : null
        const rect = levelRect(union(toBase(around, region.level), source)!, plan.level)
        for (const t of this.#layers.touch(slot, plan.level, rect)) void this.pages.request(meta.id, 'pixels', plan.level, t.tx, t.ty, true)
      }
      if (meta.mask) for (const t of this.#masks.touch(slot, region.level, want)) void this.pages.request(meta.id, 'mask', region.level, t.tx, t.ty, true)
    }
  }

  invalidate(id: string, rect: Rect, bounds: Rect | null, kind: PageKind): void {
    const slot = this.#host.slotOf(id)
    this.pages.invalidate(kind, id)
    this.atlas(kind).markMissing(slot, rect, bounds)
    this.#host.markLayer(rect, id)
  }

  residentRects(id: string, rect: Rect, kind: PageKind, cover: Rect | null): Array<{ level: number; rect: Rect }> {
    const slot = this.#host.slot(id)
    if (slot === undefined) return []
    const atlas = this.atlas(kind)
    const shown = this.#host.displayLevel()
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
    const atlas = this.atlas(kind)
    const g = atlas.geometry
    atlas.write(this.#host.slotOf(id), rect, bytes, rect.w * atlas.bpp, g.width[level]!, g.height[level]!, level)
    this.#host.markLayer(toBase(rect, level), id)
  }

  dropLevels(id: string, rect: Rect, keep: readonly number[], kind: PageKind): void {
    const slot = this.#host.slot(id)
    if (slot === undefined) return
    const atlas = this.atlas(kind)
    for (let level = 0; level < LEVELS; level++) if (!keep.includes(level)) atlas.markMissing(slot, rect, { x: 0, y: 0, w: this.#width, h: this.#height }, level)
    if (!this.#host.isAbove(id)) this.#host.addBelow(rect)
  }

  unpin(id: string): void {
    const slot = this.#host.slot(id)
    if (slot === undefined) return
    this.#layers.unpin(slot)
    this.#masks.unpin(slot)
  }

  upload(id: string, rect: Rect, rgba: Uint8Array): void {
    const slot = this.#host.slotOf(id)
    this.#layers.write(slot, rect, rgba, rect.w * 4, this.#width, this.#height)
    this.#downsampleNow('pixels', slot, rect)
    this.#host.markLayer(rect, id)
  }

  uploadMask(id: string, rect: Rect, bytes: Uint8Array, value: number): void {
    const slot = this.#host.slotOf(id)
    if (this.#masks.setSlotFill(slot, value)) this.#masks.markMissing(slot, { x: 0, y: 0, w: this.#width, h: this.#height }, null)
    this.#masks.write(slot, rect, bytes, rect.w, this.#width, this.#height)
    this.#downsampleNow('mask', slot, rect)
    this.#host.markLayer(rect, id)
  }

  downsample(encoder: GPUCommandEncoder, kind: PageKind, slot: number, rect: Rect): void {
    const atlas = this.atlas(kind)
    const engine = this.#host.engine
    const device = engine.device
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
      u.set([r.x, r.y, r.w, r.h, this.#width, this.#height, slot, level, kind === 'mask' ? 1 : 0], 0)
      f[9] = kind === 'mask' ? atlas.fillOf(slot) / 255 : 0
      const uniform = device.createBuffer({ label: 'downsample', size: 48, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
      device.queue.writeBuffer(uniform, 0, data)
      this.#host.retire(uniform)
      const pass = encoder.beginComputePass({ label: 'downsample' })
      pass.setPipeline(engine.downsamplePipeline)
      pass.setBindGroup(
        0,
        device.createBindGroup({
          layout: engine.downsamplePipeline.getBindGroupLayout(0),
          entries: [
            { binding: 0, resource: atlas.texture.createView({ dimension: '2d-array' }) },
            { binding: 1, resource: atlas.levelTexture.createView({ dimension: '2d-array' }) },
            { binding: 2, resource: { buffer: atlas.table } },
            { binding: 3, resource: { buffer: uniform } },
            { binding: 4, resource: { buffer: this.#host.levels } },
          ],
        }),
      )
      pass.dispatchWorkgroups(Math.ceil(r.w / 8), Math.ceil(r.h / 8))
      pass.end()
    }
  }

  #downsampleNow(kind: PageKind, slot: number, rect: Rect): void {
    const encoder = this.#host.engine.device.createCommandEncoder({ label: 'downsample' })
    this.downsample(encoder, kind, slot, rect)
    this.#host.submit(encoder)
  }

  dispose(): void {
    this.pages.dispose()
  }
}

import type { LayerDisplayMeta } from '../../model/display.ts'
import { clipRect, intersect, union } from '../../model/rect.ts'
import type { Rect } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'
import type { BudgetAccount } from './budget.ts'
import type { GpuEngine } from './device.ts'
import { COMPOSITE_PARAMS } from './layout.ts'
import { type CompositeStat, META_STRIDE, type Metas, MIN_CUT, prefixCut, sameRect, type Span } from './prefix.ts'
import type { Region } from './region.ts'

const PREFIX_BPP = 16
const PREFIX_MARGIN = 2

export interface PrefixHost {
  readonly engine: GpuEngine
  readonly account: BudgetAccount
  readonly layers: PageAtlas
  readonly masks: PageAtlas
  region(): Region | null
  visible(): Rect
  composite(): GPUTexture
  count(): number
  filterOn(): boolean
  filterUpdate(encoder: GPUCommandEncoder, region: Region): boolean
  writeMetas(): Metas
  compositePass(encoder: GPUCommandEncoder, target: GPUTexture, uniform: GPUBuffer, dirty: Rect, origin: { x: number; y: number }, level: number, span?: Span): void
}

const contains = (outer: Rect, inner: Rect): boolean => inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h

function toLevel(r: Rect, region: Rect & { level: number }): Rect | null {
  const n = 2 ** region.level
  const x0 = Math.max(region.x, Math.floor(r.x / n))
  const y0 = Math.max(region.y, Math.floor(r.y / n))
  const x1 = Math.min(region.x + region.w, Math.ceil((r.x + r.w) / n))
  const y1 = Math.min(region.y + region.h, Math.ceil((r.y + r.h) / n))
  return x1 > x0 && y1 > y0 ? { x: x0, y: y0, w: x1 - x0, h: y1 - y0 } : null
}

export class PrefixPass {
  readonly #host: PrefixHost
  readonly #width: number
  readonly #height: number
  readonly #compositeUniform: GPUBuffer
  readonly #prefixUniform: GPUBuffer
  readonly #placeholder: GPUTexture
  #dirty: Rect | null = null
  #cut = 0
  #firstIndex = new Map<string, number>()
  #below: Rect | null = null
  #belowFresh = false
  #prefix: GPUTexture | null = null
  #prefixAt: { level: number; cut: number; rect: Rect } | null = null
  #prefixMetas: Uint32Array | null = null
  #stale: { rect: Rect; hole: Rect } | null = null
  #refused = ''
  #evictions = 0

  constructor(device: GPUDevice, width: number, height: number, host: PrefixHost) {
    this.#host = host
    this.#width = width
    this.#height = height
    const uniform = (label: string, size: number) => device.createBuffer({ label, size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    this.#compositeUniform = uniform('composite', COMPOSITE_PARAMS.size)
    this.#prefixUniform = uniform('composite prefix', COMPOSITE_PARAMS.size)
    this.#placeholder = device.createTexture({ label: 'prefix placeholder', size: { width: 1, height: 1 }, format: 'rgba32float', usage: GPUTextureUsage.TEXTURE_BINDING })
  }

  get bytes(): number {
    return this.#prefix ? this.#prefix.width * this.#prefix.height * PREFIX_BPP : 0
  }

  get texture(): GPUTexture | null {
    return this.#prefix
  }

  get placeholder(): GPUTexture {
    return this.#placeholder
  }

  get cut(): number {
    return this.#cut
  }

  get pending(): boolean {
    return this.#dirty !== null
  }

  get evicted(): number {
    return this.#host.layers.evictions + this.#host.masks.evictions - this.#evictions
  }

  get held(): { readonly at: { level: number; cut: number; rect: Rect } | null; readonly cached: boolean; readonly texture: GPUTexture | null } {
    return { at: this.#prefixAt, cached: this.#prefixAt !== null && this.#prefixMetas !== null, texture: this.#prefix }
  }

  drop(): void {
    this.#prefix?.destroy()
    this.#prefix = null
    this.#prefixAt = null
    this.#prefixMetas = null
  }

  park(): void {
    this.drop()
    this.#stale = null
  }

  regionChanged(): void {
    this.#stale = null
    this.#dirty = { x: 0, y: 0, w: this.#width, h: this.#height }
  }

  destroy(): void {
    this.#compositeUniform.destroy()
    this.#prefixUniform.destroy()
    this.#placeholder.destroy()
    this.drop()
  }

  setOrder(order: readonly LayerDisplayMeta[], activeId: string | null, changed: boolean, first: number): boolean {
    const cut = prefixCut(order, activeId)
    const kept = cut === this.#cut && (!changed || first >= cut)
    this.#cut = cut
    this.#firstIndex.clear()
    order.forEach((m, i) => {
      if (!this.#firstIndex.has(m.id)) this.#firstIndex.set(m.id, i)
    })
    return kept
  }

  layersChanged(changed: boolean, kept: boolean): void {
    const all = { x: 0, y: 0, w: this.#width, h: this.#height }
    if (changed && kept) this.markAbove(all)
    else if (changed) this.markDirty(all)
    else if (!kept) this.#below = all
  }

  addBelow(rect: Rect): void {
    this.#below = union(this.#below, clipRect(rect, this.#width, this.#height))
  }

  belowAll(): void {
    this.#below = { x: 0, y: 0, w: this.#width, h: this.#height }
  }

  markDirty(rect: Rect): void {
    const clipped = clipRect(rect, this.#width, this.#height)
    if (!clipped) return
    this.#dirty = union(this.#dirty, clipped)
    this.#below = union(this.#below, clipped)
    this.#belowFresh = true
  }

  markAbove(rect: Rect): void {
    const clipped = clipRect(rect, this.#width, this.#height)
    if (clipped) this.#dirty = union(this.#dirty, clipped)
  }

  isAbove(id: string): boolean {
    const at = this.#firstIndex.get(id)
    return at !== undefined && this.#cut >= MIN_CUT && at >= this.#cut
  }

  markLayer(rect: Rect, id: string | null): void {
    if (id !== null && this.isAbove(id)) this.markAbove(rect)
    else this.markDirty(rect)
  }

  view(region: Rect): Rect {
    const v = this.#host.visible()
    return intersect({ x: v.x - PREFIX_MARGIN, y: v.y - PREFIX_MARGIN, w: v.w + 2 * PREFIX_MARGIN, h: v.h + 2 * PREFIX_MARGIN }, region)
  }

  encode(encoder: GPUCommandEncoder): CompositeStat | null {
    const host = this.#host
    const region = host.region()
    if (!region) return null
    const view = this.view(region)
    let rect: Rect | null = null
    const stale = this.#stale
    if (stale && !sameRect(stale.hole, view)) {
      rect = stale.rect
      this.#stale = null
    }
    const dirty = this.#dirty
    if (!dirty && !rect) return null
    this.#dirty = null
    const wasOn = host.filterOn()
    const on = dirty ? host.filterUpdate(encoder, region) : wasOn
    rect = on || wasOn ? region : union(rect, dirty ? toLevel(dirty, region) : null)
    if (!rect) return null
    const evictions = host.layers.evictions + host.masks.evictions
    if (evictions !== this.#evictions) {
      this.#evictions = evictions
      this.#below = { x: 0, y: 0, w: this.#width, h: this.#height }
    }
    const fresh = this.#belowFresh
    this.#belowFresh = false
    const cut = this.#cut
    const metas = host.writeMetas()
    const count = host.count()
    const full = (mode: CompositeStat['mode']): CompositeStat => {
      const all = union(rect, this.#stale?.rect ?? null)!
      this.#stale = null
      host.compositePass(encoder, host.composite(), this.#compositeUniform, all, region, region.level, { metas })
      return { mode, metas: count, cut, px: all.w * all.h, prefixPx: 0, upperPx: 0 }
    }
    if (!host.engine.prefixCache) return full('off')
    if (cut < MIN_CUT || view.w <= 0 || view.h <= 0) return full('none')
    if (fresh) return full('below')
    const target = this.#ensure(view, region, cut)
    if (!target) return full('budget')
    const words = cut * (META_STRIDE / 4)
    const known = this.#prefixMetas
    if (!known || known.length !== words || known.some((v, i) => v !== metas.words[i])) this.#below = { x: 0, y: 0, w: this.#width, h: this.#height }
    const below = this.#below ? intersect(toLevel(this.#below, region) ?? { x: 0, y: 0, w: 0, h: 0 }, view) : null
    this.#below = null
    let prefixPx = 0
    if (below && below.w > 0 && below.h > 0) {
      host.compositePass(encoder, target, this.#prefixUniform, below, view, region.level, { metas, end: cut, prefix: true })
      this.#prefixMetas = metas.words.slice(0, words)
      prefixPx = below.w * below.h
    }
    const inner = intersect(rect, view)
    if (inner.w > 0 && inner.h > 0) host.compositePass(encoder, host.composite(), this.#compositeUniform, inner, region, region.level, { metas, start: cut, prefixAt: view })
    if (!contains(view, rect)) this.#stale = { rect: union(this.#stale?.rect ?? null, rect)!, hole: view }
    return { mode: prefixPx > 0 ? 'build' : 'hit', metas: count, cut, px: inner.w * inner.h, prefixPx, upperPx: inner.w * inner.h }
  }

  #ensure(view: Rect, region: Region, cut: number): GPUTexture | null {
    const level = region.level
    const engine = this.#host.engine
    const at = this.#prefixAt
    const tex = this.#prefix
    const fits = tex && tex.width >= view.w && tex.height >= view.h && tex.width * tex.height <= 2 * view.w * view.h
    if (!fits) {
      this.drop()
      const w = Math.min(region.w, view.w + 64)
      const h = Math.min(region.h, view.h + 64)
      const key = `${w}x${h}@${engine.memory.total}`
      if (key === this.#refused) return null
      if (!engine.memory.request(this.#host.account, w * h * PREFIX_BPP)) {
        this.#refused = key
        return null
      }
      this.#refused = ''
      this.#prefix = engine.device.createTexture({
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
}

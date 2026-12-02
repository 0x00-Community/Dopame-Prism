import type { LayerDisplayMeta, PrefixCheck } from '../../model/display.ts'
import type { Rect } from '../../model/types.ts'
import type { PageAtlas } from './atlas.ts'
import { levelRect, MISSING, tilesOf } from './atlasGeometry.ts'
import type { GpuEngine } from './device.ts'
import { COMPOSITE_PARAMS } from './layout.ts'
import { toBase } from './pageStreamer.ts'
import { type CompositeStat, type Metas, sameRect, type Span } from './prefix.ts'
import { copyTexture, diffStats, encodeProbe, type Probe } from './readback.ts'
import type { Region } from './region.ts'

const CHECK_WAITS = 120
const CHECK_WAIT_MS = 16

export interface VerifyHost {
  readonly engine: GpuEngine
  readonly layers: PageAtlas
  readonly masks: PageAtlas
  frame(): number
  region(): Region | null
  view(region: Region): Rect
  cut(): number
  composite(): GPUTexture
  dirty(): boolean
  disposed(): boolean
  evicted(): number
  prefix(): { readonly at: { level: number; cut: number; rect: Rect } | null; readonly cached: boolean; readonly texture: GPUTexture | null }
  order(): readonly LayerDisplayMeta[]
  slot(id: string): number | undefined
  filterOn(): boolean
  createComposite(width: number, height: number): GPUTexture
  compositePass(encoder: GPUCommandEncoder, target: GPUTexture, uniform: GPUBuffer, dirty: Rect, origin: { x: number; y: number }, level: number, span?: Span): void
  writeMetas(): Metas
  submit(encoder: GPUCommandEncoder): void
  retire(buffer: GPUBuffer): void
  retireTexture(texture: GPUTexture): void
}

export class Verifier {
  readonly #host: VerifyHost
  #verified = 0
  #mismatched = 0
  #worst: unknown = null
  #probeFrame = 0

  constructor(host: VerifyHost) {
    this.#host = host
  }

  encodeFrame(encoder: GPUCommandEncoder, stat: CompositeStat): (() => Promise<void>) | null {
    const host = this.#host
    const region = host.region()
    if (!region) return null
    const view = host.view(region)
    if (view.w <= 0 || view.h <= 0) return null
    const device = host.engine.device
    const frame = host.frame()
    const missing = this.#missingIn(view, region.level, host.cut())
    const shown = copyTexture(device, encoder, host.composite(), { x: view.x - region.x, y: view.y - region.y, w: view.w, h: view.h }, 4)
    const target = host.createComposite(view.w, view.h)
    const uniform = device.createBuffer({ label: 'prefix verify', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
    host.compositePass(encoder, target, uniform, view, view, region.level)
    const fresh = copyTexture(device, encoder, target, { x: 0, y: 0, w: view.w, h: view.h }, 4)
    host.retireTexture(target)
    host.retire(uniform)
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

  probe(encoder: GPUCommandEncoder): Probe | null {
    const host = this.#host
    const at = host.engine.probe
    const region = host.region()
    if (!at || !region) return null
    const buffer = encodeProbe(host.engine.device, encoder, host.composite(), region, at)
    return buffer ? { buffer, frame: ++this.#probeFrame, filter: host.filterOn() } : null
  }

  async check(): Promise<PrefixCheck | null> {
    const host = this.#host
    for (let i = 0; i < CHECK_WAITS && host.dirty() && !host.disposed(); i++) await new Promise((r) => setTimeout(r, CHECK_WAIT_MS))
    const region = host.region()
    if (!region || host.disposed()) return null
    const view = host.view(region)
    if (view.w <= 0 || view.h <= 0) return null
    const device = host.engine.device
    const pending = host.dirty()
    const evicted = host.evicted()
    const held = host.prefix()
    const at = held.at
    const cached = held.cached
    const missing = this.#missingIn(view, region.level, host.order().length)
    const uniforms: GPUBuffer[] = []
    const uniform = () => {
      const u = device.createBuffer({ label: 'prefix check', size: COMPOSITE_PARAMS.size, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST })
      uniforms.push(u)
      return u
    }
    const textures: GPUTexture[] = []
    const encoder = device.createCommandEncoder({ label: 'prefix check' })
    const shown = copyTexture(device, encoder, host.composite(), { x: view.x - region.x, y: view.y - region.y, w: view.w, h: view.h }, 4)
    const target = host.createComposite(view.w, view.h)
    textures.push(target)
    const metas = host.writeMetas()
    host.compositePass(encoder, target, uniform(), view, view, region.level, { metas })
    const fresh = copyTexture(device, encoder, target, { x: 0, y: 0, w: view.w, h: view.h }, 4)
    let prefix: { held: () => Promise<Uint8Array>; rebuilt: () => Promise<Uint8Array> } | null = null
    const texture = host.prefix().texture
    if (cached && at && texture && sameRect(at.rect, view) && at.level === region.level) {
      const again = device.createTexture({ label: 'prefix check', size: { width: view.w, height: view.h }, format: 'rgba32float', usage: GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.COPY_SRC })
      textures.push(again)
      host.compositePass(encoder, again, uniform(), view, view, region.level, { metas, end: at.cut, prefix: true })
      prefix = {
        held: copyTexture(device, encoder, texture, { x: 0, y: 0, w: view.w, h: view.h }, 16),
        rebuilt: copyTexture(device, encoder, again, { x: 0, y: 0, w: view.w, h: view.h }, 16),
      }
    }
    host.submit(encoder)
    const [a, b] = await Promise.all([shown(), fresh()])
    const kept = prefix ? new Float32Array((await prefix.held()).buffer) : null
    const rebuilt = prefix ? new Float32Array((await prefix.rebuilt()).buffer) : null
    for (const t of textures) t.destroy()
    for (const u of uniforms) u.destroy()
    const top = diffStats(a, b, view, 1)
    const below = kept && rebuilt ? diffStats(kept, rebuilt, view, 255) : null
    return {
      cut: at?.cut ?? 0,
      metas: host.order().length,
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
      ...(host.engine.prefixVerify ? this.#take() : {}),
    }
  }

  #take(): { verified: number; mismatched: number; worst: unknown } {
    const out = { verified: this.#verified, mismatched: this.#mismatched, worst: this.#worst }
    this.#verified = 0
    this.#mismatched = 0
    this.#worst = null
    return out
  }

  #missingIn(rect: Rect, level: number, end: number): number {
    const host = this.#host
    let missing = 0
    const base = toBase(rect, level)
    for (const meta of host.order().slice(0, end)) {
      if (!meta.visible) continue
      const slot = host.slot(meta.id)
      if (slot === undefined) continue
      const r = levelRect(base, level)
      for (const atlas of [(meta.op ?? 'layer') === 'layer' ? host.layers : null, meta.mask ? host.masks : null]) {
        if (!atlas) continue
        const g = atlas.geometry
        for (const t of tilesOf(r, g.width[level]!, g.height[level]!)) if (atlas.entry(slot, level, t.tx, t.ty) === MISSING) missing++
      }
    }
    return missing
  }
}

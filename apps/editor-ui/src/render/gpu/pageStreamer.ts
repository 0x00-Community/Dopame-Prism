import type { PageKind, PageLoader } from '../../model/display.ts'
import type { Rect } from '../../model/types.ts'
import { isUniformPage } from '../../model/tileReply.ts'
import { perf } from '../../platform/perf.ts'
import { LEVELS, type PageAtlas, TILE } from './atlas.ts'

const LOAD_LANES = 6

export interface StreamStats {
  readonly loadedBytes: number
  readonly pages: number
  readonly uniformPages: number
  readonly uniformBytes: number
}

export interface PageHost {
  atlas(kind: PageKind): PageAtlas
  slot(id: string): number | undefined
  slotOf(id: string): number
  markDirty(rect: Rect): void
  usage(): Record<string, number>
}

export function toBase(rect: Rect, level: number): Rect {
  const n = 2 ** level
  return { x: rect.x * n, y: rect.y * n, w: rect.w * n, h: rect.h * n }
}

export class PageStreamer {
  readonly #host: PageHost
  #loader: PageLoader | null = null
  #onLoaded: () => void = () => {}
  readonly #inflight = new Map<string, Promise<void>>()
  readonly #generation = new Map<string, number>()
  #queued: Array<{ key: string; run: () => Promise<void> }> = []
  #running = 0
  #loadedBytes = 0
  #pages = 0
  #uniformPages = 0
  #uniformBytes = 0
  #burst: { start: number; bytes: number; pages: number; uniform: number } | null = null
  #disposed = false

  constructor(host: PageHost) {
    this.#host = host
  }

  get inflight(): number {
    return this.#inflight.size
  }

  get stats(): StreamStats {
    return { loadedBytes: this.#loadedBytes, pages: this.#pages, uniformPages: this.#uniformPages, uniformBytes: this.#uniformBytes }
  }

  setLoader(loader: PageLoader, onLoaded: () => void): void {
    this.#loader = loader
    this.#onLoaded = onLoaded
  }

  invalidate(kind: PageKind, id: string): void {
    const key = `${kind}:${id}`
    this.#generation.set(key, (this.#generation.get(key) ?? 0) + 1)
  }

  request(id: string, kind: PageKind, level: number, tx: number, ty: number): Promise<void> {
    const key = `${kind}:${id}:${level}:${tx}:${ty}`
    const existing = this.#inflight.get(key)
    if (existing) return existing
    const loader = this.#loader
    if (!loader || this.#disposed) return Promise.resolve()
    const gen = this.#generation.get(`${kind}:${id}`) ?? 0
    let settle: () => void = () => {}
    const done = new Promise<void>((resolve) => (settle = resolve))
    this.#inflight.set(key, done)
    const run = async () => {
      try {
        if (this.#disposed) return
        const g = this.#host.atlas(kind).geometry
        const rect = { x: tx * TILE, y: ty * TILE, w: Math.min(TILE, g.width[level]! - tx * TILE), h: Math.min(TILE, g.height[level]! - ty * TILE) }
        const data = await loader(id, kind, level, rect)
        if (this.#disposed) return
        const slot = this.#host.slot(id)
        if (!data || slot === undefined || (this.#generation.get(`${kind}:${id}`) ?? 0) !== gen) return
        const atlas = this.#host.atlas(kind)
        if (atlas.entry(slot, level, tx, ty) !== 0xffffffff) return
        const burst = this.#burst
        this.#pages++
        if (burst) burst.pages++
        if (isUniformPage(data)) {
          atlas.writeUniform(slot, rect, data.uniform, g.width[level]!, g.height[level]!, level)
          this.#uniformPages++
          this.#uniformBytes += rect.w * rect.h * atlas.bpp
          if (burst) burst.uniform++
        } else {
          atlas.write(slot, rect, data, rect.w * atlas.bpp, g.width[level]!, g.height[level]!, level)
          this.#loadedBytes += data.byteLength
          if (burst) burst.bytes += data.byteLength
        }
        this.#host.markDirty(toBase(rect, level))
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
      this.#burst ??= { start: performance.now(), bytes: 0, pages: 0, uniform: 0 }
      void job
        .run()
        .catch((error: unknown) => console.log(`[gpu] page load: ${String(error)}`))
        .finally(() => {
          this.#running--
          this.#pump()
          const burst = this.#burst
          if (burst && this.#running === 0 && this.#queued.length === 0) {
            this.#burst = null
            const end = performance.now()
            perf.span('gpu', 'stream', end - burst.start, { pages: burst.pages, uniform: burst.uniform, bytes: burst.bytes, t0: Math.round(burst.start), t1: Math.round(end), ...this.#host.usage() })
          }
        })
    }
  }

  resident(kind: PageKind, id: string, rect: Rect): Promise<void> {
    const slot = this.#host.slot(id)
    if (slot === undefined) return Promise.resolve()
    const atlas = this.#host.atlas(kind)
    const missing = atlas.touch(slot, 0, rect)
    atlas.pin(slot, rect)
    return Promise.all(missing.map((t) => this.request(id, kind, 0, t.tx, t.ty))).then(() => undefined)
  }

  async warm(ids: readonly string[]): Promise<void> {
    const level = LEVELS - 1
    const layers = this.#host.atlas('pixels')
    const g = layers.geometry
    const waits: Promise<void>[] = []
    for (const id of ids) {
      const slot = this.#host.slotOf(id)
      const all = { x: 0, y: 0, w: g.width[level]!, h: g.height[level]! }
      for (const t of layers.touch(slot, level, all)) waits.push(this.request(id, 'pixels', level, t.tx, t.ty))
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

  dispose(): void {
    this.#disposed = true
  }
}

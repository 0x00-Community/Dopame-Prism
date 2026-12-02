import { applyViewRotation, docToScreen, isRotated, isTransformed, sharpSampling, unrotateScreen } from '../../model/viewXf.ts'
import { type ColorProfileInfo, type DisplaySpace, type ProofSetup, profileKey } from '../../model/colorProfile.ts'
import { type ProofLut, proofPixels } from '../../model/proofLut.ts'
import { perf } from '../../platform/perf.ts'
import { displayLevel, MAX_LEVEL, TILE, type CompositeLoader, type DisplayBackend, type LayerDisplayMeta, type PageLoader, type ViewState } from '../../model/display.ts'
import type { Rect, StrokeStyle } from '../../model/types.ts'
import { pageBytes } from '../../model/tileReply.ts'
import { boxesArea, boxMinus, boxOf, centres, intersectBox, intersects, mergeBoxes, rectCorners, type Box } from './damage.ts'
import { ChunkPlane, fits, levelSize, type Tile, type TileRange } from './chunkPlane.ts'
import { drawUnder } from './checker.ts'
import { CpuMarks } from './marks.ts'
import { StrokePreview } from './strokes.ts'

const LANES = 4
const MAX_TILES = 512
const BACKGROUND = '#282828'
const SHARP_MAX = 4
const MAX_BOXES = 8
const FULL_SHARE = 0.5
const MAX_PARTIAL = 120
const PARTIAL_SHARE = 0.25

function isOpaque(pixels: Uint8ClampedArray): boolean {
  for (let i = 3; i < pixels.length; i += 4) if (pixels[i] !== 255) return false
  return true
}

const owners = new WeakMap<HTMLCanvasElement, CpuDisplay>()

export class CpuDisplay implements DisplayBackend {
  readonly kind = 'cpu' as const
  readonly width: number
  readonly height: number
  readonly #composite: CompositeLoader
  readonly #tiles = new Map<string, Tile>()
  readonly #inflight = new Set<string>()
  #queue: Array<{ key: string; level: number; tx: number; ty: number }> = []
  #running = 0
  #loader: PageLoader | null = null
  #onLoaded: () => void = () => {}
  #canvas: HTMLCanvasElement | null = null
  #ctx: CanvasRenderingContext2D | null = null
  #layers = ''
  #epoch = 0
  #frame = 0
  #level = 0
  readonly #strokes: StrokePreview
  readonly #plane: ChunkPlane
  readonly #marks = new CpuMarks()
  #prescale = 1
  #overlay: HTMLCanvasElement | null = null
  #octx: CanvasRenderingContext2D | null = null
  #smooth = false
  #key = ''
  #marksKey = ''
  #full = true
  #partials = 0
  #partialArea = 0
  #damage: Rect[] = []
  #settle: Array<() => void> = []
  readonly #dirtyAt = new Map<string, number>()

  constructor(width: number, height: number, composite: CompositeLoader) {
    this.width = width
    this.height = height
    this.#composite = composite
    this.#plane = new ChunkPlane(width, height, this.#tiles, () => this.#frame)
    this.#strokes = new StrokePreview({
      width,
      height,
      damage: (rect) => this.#damage.push(rect),
      refreshed: (rect, awaiting) => this.#refreshed(rect, awaiting),
      onLoaded: () => this.#onLoaded(),
    })
  }

  get stroking(): boolean {
    return this.#strokes.stroking
  }

  get displayLevel(): number {
    return this.#level
  }

  get memoryBytes(): number {
    return this.#tiles.size * TILE * TILE * 4 + this.#plane.memoryBytes
  }

  setLoader(loader: PageLoader, onLoaded: () => void): void {
    this.#loader = loader
    this.#onLoaded = onLoaded
  }

  setLayers(order: readonly LayerDisplayMeta[]): void {
    const key = JSON.stringify(order)
    if (key !== this.#layers) {
      this.#layers = key
      this.#markStale({ x: 0, y: 0, w: this.width, h: this.height })
    }
  }

  #colorKey = ''

  setColor(profile: ColorProfileInfo | null): void {
    const key = profileKey(profile)
    if (key === this.#colorKey) return
    this.#colorKey = key
    this.#markStale({ x: 0, y: 0, w: this.width, h: this.height })
  }

  #proof: ProofSetup | null = null
  #proofLut: ProofLut | null = null
  #gamutWarn = false

  get displaySpace(): DisplaySpace {
    return 'srgb'
  }

  setProof(setup: ProofSetup | null): void {
    if (setup === this.#proof) return
    const before = this.#proof === 'cmyk'
    this.#proof = setup
    if (this.#proofLut && before !== (setup === 'cmyk')) this.#markStale({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setProofLut(lut: ProofLut | null, warn: boolean): void {
    if (lut === this.#proofLut && warn === this.#gamutWarn) return
    this.#proofLut = lut
    this.#gamutWarn = warn
    this.#markStale({ x: 0, y: 0, w: this.width, h: this.height })
  }

  setSelection(rect: Rect | null, bytes?: Uint8Array): void {
    this.#marks.setSelection(rect, bytes)
    this.#onLoaded()
  }

  invalidate(_id: string, rect: Rect): void {
    this.#markStale(rect)
  }

  warm(): Promise<void> {
    return Promise.resolve()
  }

  settle(): Promise<number> {
    if (this.#inflight.size === 0 && this.#queue.length === 0) return Promise.resolve(0)
    return new Promise((resolve) => this.#settle.push(() => resolve(0)))
  }

  residentRects(): Array<{ level: number; rect: Rect }> {
    return []
  }

  uploadAt(_id: string, _kind: 'pixels' | 'mask', level: number, rect: Rect): void {
    const n = 2 ** level
    this.#markStale({ x: rect.x * n, y: rect.y * n, w: rect.w * n, h: rect.h * n })
  }

  uploadMask(_id: string, rect: Rect): void {
    this.#markStale(rect)
  }

  release(): void {
    this.#markStale({ x: 0, y: 0, w: this.width, h: this.height })
  }

  unpin(): void {}

  async readPixels(source: 'composite' | { layer: string }, rect: Rect): Promise<Uint8Array> {
    const bytes = source === 'composite' ? await this.#composite(rect, 0) : await this.#loader?.(source.layer, 'pixels', 0, rect)
    return bytes ? pageBytes(bytes, rect.w, rect.h) : new Uint8Array(rect.w * rect.h * 4)
  }

  async readMask(id: string, rect: Rect): Promise<Uint8Array> {
    const bytes = await this.#loader?.(id, 'mask', 0, rect)
    return bytes ? pageBytes(bytes, rect.w, rect.h) : new Uint8Array(rect.w * rect.h).fill(255)
  }

  readFilterPreview(): Promise<null> {
    return Promise.resolve(null)
  }

  setTransform(): void {}
  setHidden(): void {}
  setOffset(): void {}
  setFloat(): void {}
  setAdjust(): void {}
  setFilter(): void {}
  bakeAdjust(): void {}

  beginStroke(style: StrokeStyle): void {
    this.#strokes.begin(style)
  }

  recolorStroke(color: readonly [number, number, number]): void {
    this.#strokes.recolor(color)
  }

  addDualDabs(): void {}

  addDabs(dabs: readonly number[]): void {
    this.#strokes.add(dabs)
  }

  endStroke(): Promise<Rect | null> {
    return this.#strokes.end()
  }

  attach(canvas: HTMLCanvasElement, overlay?: HTMLCanvasElement | null): void {
    if (this.#canvas !== canvas) {
      this.#canvas = canvas
      this.#ctx = canvas.getContext('2d')
      this.#full = true
    }
    const marks = overlay ?? null
    if (this.#overlay !== marks) {
      this.#overlay = marks
      this.#octx = marks?.getContext('2d') ?? null
      this.#marksKey = ''
      this.#full = true
    }
  }

  frame(view: ViewState): void {
    const ctx = this.#ctx
    const canvas = this.#canvas
    if (!ctx || !canvas) return
    const t0 = performance.now()
    this.#frame++
    const s = view.zoom * view.dpr
    const w = canvas.width
    const h = canvas.height
    let level = displayLevel(view.zoom, view.dpr, MAX_LEVEL)
    const sharp = sharpSampling(view, view.dpr) && level === 0
    const k = sharp ? Math.min(SHARP_MAX, Math.ceil(s)) : 1
    this.#smooth = s * 2 ** level < 1 || (sharp && (k >= s || isRotated(view)))
    this.#prescale = this.#smooth && k >= 2 ? k : 1
    const visible = this.#area(view, w, h, null)
    while (level < MAX_LEVEL && !fits(this.#tileRange(view, level, visible), this.#prescale)) {
      level++
      this.#prescale = 1
      this.#smooth = true
    }
    this.#level = level
    this.#touch(view, level, w, h)
    this.#plane.sync(this.#tileRange(view, level, visible), level, this.#prescale)
    this.#strokes.advance()
    const viewKey = [w, h, view.zoom, view.panX, view.panY, view.rotation, view.flip ? 1 : 0, view.dpr].join(',')
    const key = [viewKey, view.checker.cell, view.checker.light, view.checker.dark, view.background?.join(',') ?? '', view.artboards?.map((r) => `${r.x},${r.y},${r.w},${r.h}`).join(';') ?? ''].join('|')
    const own = owners.get(canvas) === this
    const octx = this.#octx
    const marks = this.#marks.key(view, viewKey)
    const boxes = mergeBoxes(this.#damage.flatMap((r) => this.#deviceBox(view, r, w, h) ?? []), MAX_BOXES)
    this.#damage = []
    let painted = 0
    if (!own || this.#full || key !== this.#key || (!octx && (marks !== this.#marksKey || boxes.length > 0))) {
      painted = w * h
    } else if (boxes.length > 0) {
      const area = boxesArea(boxes)
      painted = area > FULL_SHARE * w * h || this.#partials >= MAX_PARTIAL || this.#partialArea + area > PARTIAL_SHARE * w * h ? w * h : area
    }
    if (painted === w * h) {
      this.#paint(ctx, view, null)
      if (!octx) this.#marks.draw(ctx, view, w, h)
      owners.set(canvas, this)
      this.#key = key
      this.#full = false
      this.#partials = 0
      this.#partialArea = 0
      if (!octx) this.#marksKey = marks
      else if (!own) this.#marksKey = ''
    } else if (painted > 0) {
      for (const box of boxes) this.#paint(ctx, view, box)
      this.#partials++
      this.#partialArea += painted
    }
    if (octx && marks !== this.#marksKey) {
      this.#marks.drawOverlay(octx, view, w, h, marks)
      this.#marksKey = marks
    }
    this.#trim()
    this.#plane.evict()
    this.#pump()
    perf.sample('cpu:frame', performance.now() - t0)
    if (painted > 0) perf.sample('cpu:painted', painted / (w * h))
  }

  #touch(view: ViewState, level: number, w: number, h: number): void {
    const range = this.#tileRange(view, level, this.#area(view, w, h, null))
    if (!range) return
    for (let ty = range.ty0; ty < range.ty1; ty++) {
      for (let tx = range.tx0; tx < range.tx1; tx++) {
        const key = `${level}:${tx}:${ty}`
        const tile = this.#tiles.get(key)
        if (!tile || tile.stale) this.#request(key, level, tx, ty)
        if (tile) tile.used = this.#frame
        this.#plane.touch(key)
      }
    }
  }

  #area(view: ViewState, w: number, h: number, box: Box | null): Box | null {
    const s = view.zoom * view.dpr
    const corners = rectCorners(box ? { x: box.x0, y: box.y0, w: box.x1 - box.x0, h: box.y1 - box.y0 } : { x: 0, y: 0, w, h }).map(([x, y]) =>
      unrotateScreen(view, w, h, x, y),
    )
    const x0 = Math.max(Math.min(...corners.map((c) => c[0])), view.panX)
    const y0 = Math.max(Math.min(...corners.map((c) => c[1])), view.panY)
    const x1 = Math.min(Math.max(...corners.map((c) => c[0])), view.panX + this.width * s)
    const y1 = Math.min(Math.max(...corners.map((c) => c[1])), view.panY + this.height * s)
    return x1 > x0 && y1 > y0 ? { x0, y0, x1, y1 } : null
  }

  #tileRange(view: ViewState, level: number, area: Box | null): TileRange | null {
    if (!area) return null
    const step = view.zoom * view.dpr * 2 ** level * TILE
    return {
      tx0: Math.max(0, Math.floor((area.x0 - view.panX) / step)),
      ty0: Math.max(0, Math.floor((area.y0 - view.panY) / step)),
      tx1: Math.min(Math.ceil(levelSize(this.width, level) / TILE), Math.ceil((area.x1 - view.panX) / step)),
      ty1: Math.min(Math.ceil(levelSize(this.height, level) / TILE), Math.ceil((area.y1 - view.panY) / step)),
    }
  }

  #deviceBox(view: ViewState, rect: Rect, w: number, h: number): Box | null {
    return boxOf(
      rectCorners(rect).map(([x, y]) => docToScreen(view, view.dpr, w, h, x, y)),
      2,
      w,
      h,
    )
  }

  #paint(ctx: CanvasRenderingContext2D, view: ViewState, box: Box | null): void {
    const w = this.#canvas?.width ?? 0
    const h = this.#canvas?.height ?? 0
    ctx.save()
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.globalAlpha = 1
    const bounds = box ?? { x0: 0, y0: 0, x1: w, y1: h }
    if (box) {
      ctx.beginPath()
      ctx.rect(box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0)
      ctx.clip()
    } else ctx.clearRect(0, 0, w, h)
    const background = view.background ? `rgb(${view.background.join(', ')})` : BACKGROUND
    const area = this.#area(view, w, h, box)
    const range = this.#tileRange(view, this.#level, area)
    const s = view.zoom * view.dpr
    const within = box && area ? { x0: (area.x0 - view.panX) / s, y0: (area.y0 - view.panY) / s, x1: (area.x1 - view.panX) / s, y1: (area.y1 - view.panY) / s } : null
    if (!isTransformed(view) && Number.isInteger(view.panX) && Number.isInteger(view.panY)) {
      const [dx0, dx1] = centres(view.panX, view.panX + this.width * s)
      const [dy0, dy1] = centres(view.panY, view.panY + this.height * s)
      const doc = intersectBox(bounds, { x0: dx0, y0: dy0, x1: dx1, y1: dy1 })
      if (doc && area && range) {
        for (const b of this.#checkerBoxes(view, range, doc)) drawUnder(ctx, b, view, background, w, h)
        ctx.imageSmoothingEnabled = this.#smooth
        this.#plane.draw(ctx, view, area, doc, this.#level)
        this.#strokes.draw(ctx, view, within)
      }
      ctx.fillStyle = background
      for (const b of boxMinus(bounds, doc)) ctx.fillRect(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0)
    } else {
      ctx.fillStyle = background
      ctx.fillRect(bounds.x0, bounds.y0, bounds.x1 - bounds.x0, bounds.y1 - bounds.y0)
      applyViewRotation(ctx, view, w, h)
      if (area && range) {
        ctx.save()
        ctx.beginPath()
        ctx.rect(area.x0, area.y0, area.x1 - area.x0, area.y1 - area.y0)
        ctx.clip()
        ctx.setTransform(1, 0, 0, 1, 0, 0)
        drawUnder(ctx, bounds, view, background, w, h)
        applyViewRotation(ctx, view, w, h)
        ctx.imageSmoothingEnabled = this.#smooth
        this.#plane.draw(ctx, view, area, null, this.#level)
        this.#strokes.draw(ctx, view, within)
        ctx.restore()
      }
    }
    ctx.restore()
  }

  #checkerBoxes(view: ViewState, range: TileRange, doc: Box): Box[] {
    const level = this.#level
    const step = 2 ** level * TILE
    const s = view.zoom * view.dpr
    const out: Box[] = []
    for (let ty = range.ty0; ty < range.ty1; ty++) {
      for (let tx = range.tx0; tx < range.tx1; tx++) {
        if (this.#opaqueAt(level, tx, ty)) continue
        const box = intersectBox(doc, {
          x0: Math.floor(view.panX + tx * step * s),
          y0: Math.floor(view.panY + ty * step * s),
          x1: Math.ceil(view.panX + (tx + 1) * step * s),
          y1: Math.ceil(view.panY + (ty + 1) * step * s),
        })
        if (box) out.push(box)
      }
    }
    return mergeBoxes(out, MAX_BOXES)
  }

  #opaqueAt(level: number, tx: number, ty: number): boolean {
    const tile = this.#tiles.get(`${level}:${tx}:${ty}`)
    if (tile) return tile.opaque
    return this.#plane.parent(level, tx, ty)?.tile.opaque ?? false
  }

  destroy(): void {
    if (this.#canvas && owners.get(this.#canvas) === this) {
      owners.delete(this.#canvas)
      if (this.#overlay) {
        this.#overlay.width = 0
        this.#overlay.height = 0
      }
    }
    this.#strokes.destroy()
    this.#tiles.clear()
    this.#plane.destroy()
    this.#queue = []
  }

  #tileRect(key: string): Rect {
    const [level, tx, ty] = key.split(':').map(Number) as [number, number, number]
    const n = 2 ** level
    const w = Math.min(TILE, levelSize(this.width, level) - tx * TILE)
    const h = Math.min(TILE, levelSize(this.height, level) - ty * TILE)
    return { x: tx * TILE * n, y: ty * TILE * n, w: w * n, h: h * n }
  }

  #markStale(rect: Rect): void {
    this.#epoch++
    for (const key of [...this.#tiles.keys(), ...this.#inflight]) {
      if (!intersects(rect, this.#tileRect(key))) continue
      this.#dirtyAt.set(key, this.#epoch)
      const tile = this.#tiles.get(key)
      if (tile) tile.stale = true
    }
    this.#strokes.stale(rect, this.#epoch)
    this.#onLoaded()
  }

  #request(key: string, level: number, tx: number, ty: number): void {
    if (this.#inflight.has(key) || this.#queue.some((q) => q.key === key)) return
    this.#queue.push({ key, level, tx, ty })
  }

  #pump(): void {
    while (this.#running < LANES && this.#queue.length > 0) {
      const job = this.#queue.shift()!
      this.#running++
      this.#inflight.add(job.key)
      void this.#load(job).finally(() => {
        this.#running--
        this.#inflight.delete(job.key)
        this.#pump()
        if (this.#inflight.size === 0 && this.#queue.length === 0) {
          for (const done of this.#settle.splice(0)) done()
        }
      })
    }
  }

  async #load(job: { key: string; level: number; tx: number; ty: number }): Promise<void> {
    const lw = levelSize(this.width, job.level)
    const lh = levelSize(this.height, job.level)
    const rect = { x: job.tx * TILE, y: job.ty * TILE, w: Math.min(TILE, lw - job.tx * TILE), h: Math.min(TILE, lh - job.ty * TILE) }
    const epoch = this.#epoch
    const lut = this.#proofLut
    const colours = lut !== null && this.#proof === 'cmyk'
    const warn = lut !== null && this.#gamutWarn
    const bytes = await this.#composite(rect, job.level, colours || warn)
    if (!bytes) return
    const pixels = new Uint8ClampedArray(rect.w * rect.h * 4)
    pixels.set(bytes.subarray(0, pixels.length))
    if (lut && (colours || warn)) {
      const shown = colours ? null : await this.#composite(rect, job.level)
      if (!colours && !shown) return
      proofPixels(pixels, lut, warn, shown ? new Uint8ClampedArray(shown.buffer, shown.byteOffset, pixels.length) : null)
    }
    const image = new ImageData(pixels, rect.w, rect.h)
    const stale = (this.#dirtyAt.get(job.key) ?? 0) > epoch
    this.#tiles.set(job.key, { image, w: rect.w, h: rect.h, opaque: isOpaque(pixels), epoch, stale, used: this.#frame })
    this.#damage.push(this.#tileRect(job.key))
    this.#onLoaded()
  }

  #trim(): void {
    if (this.#tiles.size <= MAX_TILES) return
    const old = [...this.#tiles.entries()].filter(([, t]) => t.used < this.#frame).sort((a, b) => a[1].used - b[1].used)
    for (const [key] of old.slice(0, this.#tiles.size - MAX_TILES)) {
      this.#tiles.delete(key)
      this.#dirtyAt.delete(key)
    }
  }

  #refreshed(rect: Rect, awaiting: number): boolean {
    const level = this.#level
    const n = 2 ** level
    for (let ty = Math.floor(rect.y / n / TILE); ty <= Math.floor((rect.y + rect.h - 1) / n / TILE); ty++) {
      for (let tx = Math.floor(rect.x / n / TILE); tx <= Math.floor((rect.x + rect.w - 1) / n / TILE); tx++) {
        const tile = this.#tiles.get(`${level}:${tx}:${ty}`)
        if (!tile || tile.stale || tile.epoch < awaiting) return false
      }
    }
    return true
  }

}

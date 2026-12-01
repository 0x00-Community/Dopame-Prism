import { applyViewRotation, docToScreen, isRotated, isTransformed, sharpSampling, unrotateScreen, viewRotationMatrix } from '../../model/viewXf.ts'
import { type ColorProfileInfo, type DisplaySpace, type ProofSetup, profileKey } from '../../model/colorProfile.ts'
import { type ProofLut, proofPixels } from '../../model/proofLut.ts'
import { perf } from '../../platform/perf.ts'
import { displayLevel, type CompositeLoader, type DisplayBackend, type LayerDisplayMeta, type PageLoader, type ViewState } from '../../model/display.ts'
import type { Rect, StrokeStyle } from '../../model/types.ts'
import { pageBytes } from '../../model/tileReply.ts'
import { apply, invert, type Affine } from '../../model/geometry/affine.ts'
import { boxesArea, boxMinus, boxOf, centres, intersectBox, mergeBoxes, rectCorners, type Box } from './damage.ts'
import { extend, upscale } from './upscale.ts'
import { chunkAt, type ChunkRect } from './plane.ts'

const TILE = 256
const MAX_LEVEL = 4
const LANES = 4
const MAX_TILES = 512
const ANTS_MAX = 2048
const STROKE_TIMEOUT_MS = 5000
const BACKGROUND = '#282828'
const SHARP_MAX = 4
const MAX_BOXES = 8
const FULL_SHARE = 0.5
const MAX_PARTIAL = 120
const PARTIAL_SHARE = 0.25
const PLANE_SIDE = 8192
const CHUNK = 1024
const APRON = 4

interface Tile {
  readonly image: ImageData
  readonly w: number
  readonly h: number
  readonly opaque: boolean
  epoch: number
  stale: boolean
  used: number
}

interface Chunk extends ChunkRect {
  readonly canvas: HTMLCanvasElement
  readonly i: number
  readonly j: number
  readonly slots: Map<string, Tile | null>
  used: number
}

interface Plane {
  readonly level: number
  readonly k: number
  readonly chunks: Map<string, Chunk>
}

interface TileRange {
  readonly tx0: number
  readonly ty0: number
  readonly tx1: number
  readonly ty1: number
}

interface PendingStroke {
  readonly style: StrokeStyle
  readonly dabs: readonly number[]
  readonly rect: Rect
  readonly ended: number
  awaiting: number
}

function intersects(a: Rect, b: Rect): boolean {
  return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h
}

function isOpaque(pixels: Uint8ClampedArray): boolean {
  for (let i = 3; i < pixels.length; i += 4) if (pixels[i] !== 255) return false
  return true
}

function levelSize(size: number, level: number): number {
  return Math.ceil(size / 2 ** level)
}

const owners = new WeakMap<HTMLCanvasElement, CpuDisplay>()
let checkerTile: { key: string; canvas: HTMLCanvasElement } | null = null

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
  #stroke: { style: StrokeStyle; dabs: number[] } | null = null
  #pending: PendingStroke[] = []
  #sharp = new Map<string, { tile: Tile; k: number; image: ImageData; used: number }>()
  #plane: Plane | null = null
  #spare: HTMLCanvasElement[] = []
  #blank: ImageData | null = null
  #padBlank: ImageData | null = null
  #prescale = 1
  #retry: ReturnType<typeof setTimeout> | null = null
  #selection: { rect: Rect; canvas: HTMLCanvasElement; scale: number } | null = null
  #selectionVersion = 0
  #overlay: HTMLCanvasElement | null = null
  #octx: CanvasRenderingContext2D | null = null
  #smooth = false
  #key = ''
  #marksKey = ''
  #full = true
  #partials = 0
  #partialArea = 0
  #damage: Rect[] = []
  #strokeShown = 0
  #settle: Array<() => void> = []
  readonly #dirtyAt = new Map<string, number>()

  constructor(width: number, height: number, composite: CompositeLoader) {
    this.width = width
    this.height = height
    this.#composite = composite
  }

  get stroking(): boolean {
    return this.#stroke !== null
  }

  get displayLevel(): number {
    return this.#level
  }

  get memoryBytes(): number {
    const plane = [...(this.#plane?.chunks.values() ?? [])].reduce((sum, c) => sum + c.canvas.width * c.canvas.height * 4, 0)
    return this.#tiles.size * TILE * TILE * 4 + plane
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
    this.#selection = rect && bytes ? { rect, ...this.#ants(rect, bytes) } : null
    this.#selectionVersion++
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
    this.#stroke = { style, dabs: [] }
    this.#strokeShown = 0
  }

  recolorStroke(color: readonly [number, number, number]): void {
    if (!this.#stroke) return
    this.#stroke = { ...this.#stroke, style: { ...this.#stroke.style, color } }
    this.#damageDabs(this.#stroke.style, this.#stroke.dabs, 0)
  }

  addDualDabs(): void {}

  addDabs(dabs: readonly number[]): void {
    this.#stroke?.dabs.push(...dabs)
  }

  endStroke(): Promise<Rect | null> {
    const stroke = this.#stroke
    this.#stroke = null
    if (!stroke || stroke.dabs.length === 0) return Promise.resolve(null)
    if (stroke.dabs.length > this.#strokeShown) this.#damageDabs(stroke.style, stroke.dabs, this.#strokeShown)
    const r = Math.max(stroke.style.size / 2, 0.5)
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = 0; i < stroke.dabs.length; i += 2) {
      x0 = Math.min(x0, stroke.dabs[i]! - r)
      y0 = Math.min(y0, stroke.dabs[i + 1]! - r)
      x1 = Math.max(x1, stroke.dabs[i]! + r)
      y1 = Math.max(y1, stroke.dabs[i + 1]! + r)
    }
    const rx = Math.max(0, Math.floor(x0))
    const ry = Math.max(0, Math.floor(y0))
    const rect = { x: rx, y: ry, w: Math.min(this.width, Math.ceil(x1)) - rx, h: Math.min(this.height, Math.ceil(y1)) - ry }
    if (rect.w <= 0 || rect.h <= 0) return Promise.resolve(null)
    this.#pending.push({ style: stroke.style, dabs: stroke.dabs, rect, ended: performance.now(), awaiting: Infinity })
    return Promise.resolve(rect)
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
    while (level < MAX_LEVEL && !this.#fits(this.#tileRange(view, level, visible), this.#prescale)) {
      level++
      this.#prescale = 1
      this.#smooth = true
    }
    this.#level = level
    this.#touch(view, level, w, h)
    this.#sync(this.#tileRange(view, level, visible), level)
    this.#pruneStrokes()
    if (this.#stroke && this.#stroke.dabs.length > this.#strokeShown) {
      this.#damageDabs(this.#stroke.style, this.#stroke.dabs, this.#strokeShown)
      this.#strokeShown = this.#stroke.dabs.length
    }
    const viewKey = [w, h, view.zoom, view.panX, view.panY, view.rotation, view.flip ? 1 : 0, view.dpr].join(',')
    const key = [viewKey, view.checker.cell, view.checker.light, view.checker.dark, view.background?.join(',') ?? '', view.artboards?.map((r) => `${r.x},${r.y},${r.w},${r.h}`).join(';') ?? ''].join('|')
    const own = owners.get(canvas) === this
    const octx = this.#octx
    const marks = this.#marksOf(view, viewKey)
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
      if (!octx) this.#drawMarks(ctx, view, w, h)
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
      this.#drawOverlay(octx, view, w, h, marks)
      this.#marksKey = marks
    }
    this.#trim()
    for (const [tileKey, entry] of this.#sharp) if (entry.used !== this.#frame) this.#sharp.delete(tileKey)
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
        const sharp = this.#sharp.get(key)
        if (sharp) sharp.used = this.#frame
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
        for (const b of this.#checkerBoxes(view, range, doc)) this.#under(ctx, b, view, background)
        ctx.imageSmoothingEnabled = this.#smooth
        this.#drawChunks(ctx, view, area, doc)
        this.#drawStrokes(ctx, view, within)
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
        this.#under(ctx, bounds, view, background, w, h)
        applyViewRotation(ctx, view, w, h)
        ctx.imageSmoothingEnabled = this.#smooth
        this.#drawChunks(ctx, view, area, null)
        this.#drawStrokes(ctx, view, within)
        ctx.restore()
      }
    }
    ctx.restore()
  }

  #drawChunks(ctx: CanvasRenderingContext2D, view: ViewState, area: Box, doc: Box | null): void {
    const plane = this.#plane
    if (!plane || plane.level !== this.#level) return
    const u = (2 ** plane.level * view.zoom * view.dpr) / plane.k
    const chunks = [...plane.chunks.values()].filter((c) => c.used === this.#frame).sort((a, b) => a.j - b.j || a.i - b.i)
    for (const c of chunks) {
      const x = view.panX + c.x0 * u
      const y = view.panY + c.y0 * u
      if (x >= area.x1 || y >= area.y1 || x + c.cw * u <= area.x0 || y + c.ch * u <= area.y0) continue
      const cut = doc && [...c.slots.values()].some((t) => t && !t.opaque) ? this.#seams(view, c, u, doc) : null
      if (cut) {
        ctx.save()
        ctx.beginPath()
        ctx.rect(cut.x0, cut.y0, cut.x1 - cut.x0, cut.y1 - cut.y0)
        ctx.clip()
      }
      ctx.drawImage(c.canvas, x, y, c.cw * u, c.ch * u)
      if (cut) ctx.restore()
    }
  }

  #seams(view: ViewState, c: Chunk, u: number, doc: Box): Box | null {
    const box = {
      x0: Math.ceil(view.panX + c.x0 * u),
      y0: Math.ceil(view.panY + c.y0 * u),
      x1: Math.ceil(view.panX + c.x1 * u),
      y1: Math.ceil(view.panY + c.y1 * u),
    }
    return intersectBox(box, doc) ?? { x0: 0, y0: 0, x1: 0, y1: 0 }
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
    return this.#parent(level, tx, ty)?.tile.opaque ?? false
  }

  #marksOf(view: ViewState, viewKey: string): string {
    const sel = this.#selection && !view.hideSelection ? [this.#selectionVersion, view.selectionOffset.join(), view.selectionInverse?.join() ?? ''].join(';') : ''
    const c = view.cursor
    const cursor = c ? [c.x, c.y, c.radius].join() : ''
    const l = view.line
    const line = l ? [l.x0, l.y0, l.x1, l.y1].join() : ''
    return sel || cursor || line ? [viewKey, sel, cursor, line].join('/') : ''
  }

  #drawMarks(ctx: CanvasRenderingContext2D, view: ViewState, w: number, h: number, ox = 0, oy = 0): void {
    ctx.save()
    ctx.setTransform(1, 0, 0, 1, -ox, -oy)
    if (isTransformed(view)) {
      const [a, b, c, d, e, f] = viewRotationMatrix(view, w, h)
      ctx.transform(a, b, c, d, e, f)
    }
    this.#drawSelection(ctx, view)
    this.#drawCursor(ctx, view, ox, oy)
    ctx.restore()
  }

  #marksBox(view: ViewState, w: number, h: number): Box | null {
    const points: Array<[number, number]> = []
    const sel = this.#selection
    if (sel && !view.hideSelection) {
      const m = 1 / sel.scale
      const fwd = view.selectionInverse ? invert(view.selectionInverse as Affine) : null
      const [ox, oy] = fwd ? [0, 0] : view.selectionOffset
      const area = { x: sel.rect.x + ox - m, y: sel.rect.y + oy - m, w: sel.canvas.width * m, h: sel.canvas.height * m }
      for (const [x, y] of rectCorners(area)) {
        const [dx, dy] = fwd ? apply(fwd, x, y) : [x, y]
        points.push(docToScreen(view, view.dpr, w, h, dx, dy))
      }
    }
    const c = view.cursor
    if (c) {
      const r = Math.max(c.radius * view.zoom * view.dpr, 2 * view.dpr) + 2 * view.dpr
      points.push([c.x - r, c.y - r], [c.x + r, c.y + r])
    }
    const l = view.line
    if (l) points.push([l.x0, l.y0], [l.x1, l.y1])
    return points.length ? boxOf(points, 2 * view.dpr + 2, w, h) : null
  }

  #drawOverlay(octx: CanvasRenderingContext2D, view: ViewState, w: number, h: number, marks: string): void {
    const overlay = octx.canvas
    const box = marks ? this.#marksBox(view, w, h) : null
    const bw = box ? box.x1 - box.x0 : 0
    const bh = box ? box.y1 - box.y0 : 0
    if (overlay.width !== bw || overlay.height !== bh) {
      overlay.width = bw
      overlay.height = bh
    } else if (bw > 0 && bh > 0) {
      octx.setTransform(1, 0, 0, 1, 0, 0)
      octx.clearRect(0, 0, bw, bh)
    }
    if (!box) return
    const dpr = view.dpr
    overlay.style.left = `${box.x0 / dpr}px`
    overlay.style.top = `${box.y0 / dpr}px`
    overlay.style.width = `${bw / dpr}px`
    overlay.style.height = `${bh / dpr}px`
    this.#drawMarks(octx, view, w, h, box.x0, box.y0)
  }

  destroy(): void {
    if (this.#canvas && owners.get(this.#canvas) === this) {
      owners.delete(this.#canvas)
      if (this.#overlay) {
        this.#overlay.width = 0
        this.#overlay.height = 0
      }
    }
    if (this.#retry) clearTimeout(this.#retry)
    this.#retry = null
    this.#tiles.clear()
    this.#sharp.clear()
    for (const c of this.#plane?.chunks.values() ?? []) {
      c.canvas.width = 0
      c.canvas.height = 0
    }
    this.#plane = null
    this.#queue = []
    this.#pending = []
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
    for (const p of this.#pending) if (p.awaiting === Infinity && intersects(rect, p.rect)) p.awaiting = this.#epoch
    this.#onLoaded()
  }

  #fits(range: TileRange | null, k: number): boolean {
    return !range || ((range.tx1 - range.tx0) * TILE * k <= PLANE_SIDE && (range.ty1 - range.ty0) * TILE * k <= PLANE_SIDE)
  }

  #sync(range: TileRange | null, level: number): void {
    if (!range || range.tx1 <= range.tx0 || range.ty1 <= range.ty0) return
    const k = this.#prescale
    const lw = levelSize(this.width, level)
    const lh = levelSize(this.height, level)
    const per = Math.max(1, Math.floor(CHUNK / (TILE * k)))
    let plane = this.#plane
    if (!plane || plane.level !== level || plane.k !== k) {
      for (const c of plane?.chunks.values() ?? []) this.#spare.push(c.canvas)
      plane = { level, k, chunks: new Map() }
      this.#plane = plane
    }
    const cols = Math.ceil(lw / TILE)
    const rows = Math.ceil(lh / TILE)
    const i0 = Math.floor(Math.max(0, range.tx0 - 1) / per)
    const j0 = Math.floor(Math.max(0, range.ty0 - 1) / per)
    const i1 = Math.floor((Math.min(cols, range.tx1 + 1) - 1) / per)
    const j1 = Math.floor((Math.min(rows, range.ty1 + 1) - 1) / per)
    for (const [key, c] of plane.chunks) {
      if (c.i < i0 || c.i > i1 || c.j < j0 || c.j > j1) {
        plane.chunks.delete(key)
        this.#spare.push(c.canvas)
      }
    }
    const vi0 = Math.floor(range.tx0 / per)
    const vj0 = Math.floor(range.ty0 / per)
    const vi1 = Math.floor((range.tx1 - 1) / per)
    const vj1 = Math.floor((range.ty1 - 1) / per)
    for (let j = vj0; j <= vj1; j++) {
      for (let i = vi0; i <= vi1; i++) {
        const key = `${i}:${j}`
        let c = plane.chunks.get(key)
        if (!c) {
          const rect = chunkAt(i, j, lw * k, lh * k, per * TILE * k, APRON)
          const canvas = this.#spare.pop() ?? document.createElement('canvas')
          canvas.width = rect.cw
          canvas.height = rect.ch
          c = { ...rect, canvas, i, j, slots: new Map(), used: 0 }
          plane.chunks.set(key, c)
        }
        c.used = this.#frame
        this.#fill(c, level, k, range)
      }
    }
    for (const canvas of this.#spare.splice(8)) {
      canvas.width = 0
      canvas.height = 0
    }
  }

  #fill(c: Chunk, level: number, k: number, range: TileRange): void {
    const side = TILE * k
    const tx0 = Math.max(range.tx0, Math.floor(c.x0 / side))
    const ty0 = Math.max(range.ty0, Math.floor(c.y0 / side))
    const tx1 = Math.min(range.tx1, Math.ceil((c.x0 + c.cw) / side))
    const ty1 = Math.min(range.ty1, Math.ceil((c.y0 + c.ch) / side))
    for (let ty = ty0; ty < ty1; ty++) {
      for (let tx = tx0; tx < tx1; tx++) {
        const slot = `${tx}:${ty}`
        const tile = this.#tiles.get(`${level}:${tx}:${ty}`)
        const parent = tile ? null : this.#parent(level, tx, ty)
        const token = tile ?? parent?.tile ?? null
        if (c.slots.has(slot) && c.slots.get(slot) === token) continue
        const image = tile ? this.#scaled(`${level}:${tx}:${ty}`, tile, k) : parent ? parent.image(k) : c.slots.get(slot) ? this.#empty(k) : null
        if (image) c.canvas.getContext('2d')?.putImageData(this.#edged(image, level, k, tx, ty), tx * side - c.x0, ty * side - c.y0)
        c.slots.set(slot, token)
      }
    }
  }

  #parent(level: number, tx: number, ty: number): { tile: Tile; image: (k: number) => ImageData } | null {
    for (let p = level + 1; p <= MAX_LEVEL; p++) {
      const f = 2 ** (p - level)
      const parent = this.#tiles.get(`${p}:${Math.floor(tx / f)}:${Math.floor(ty / f)}`)
      if (!parent) continue
      const sx = ((tx % f) * TILE) / f
      const sy = ((ty % f) * TILE) / f
      const sw = Math.min(TILE / f, parent.w - sx)
      const sh = Math.min(TILE / f, parent.h - sy)
      if (sw <= 0 || sh <= 0) return null
      const image = (k: number) => new ImageData(upscale(parent.image.data, parent.w, parent.h, f * k, sx, sy, sw, sh), sw * f * k, sh * f * k)
      return { tile: parent, image }
    }
    return null
  }

  #scaled(key: string, tile: Tile, k: number): ImageData {
    if (k < 2) return tile.image
    const hit = this.#sharp.get(key)
    if (hit && hit.tile === tile && hit.k === k) {
      hit.used = this.#frame
      return hit.image
    }
    const image = new ImageData(upscale(tile.image.data, tile.w, tile.h, k), tile.w * k, tile.h * k)
    this.#sharp.set(key, { tile, k, image, used: this.#frame })
    return image
  }

  #edged(image: ImageData, level: number, k: number, tx: number, ty: number): ImageData {
    const lw = levelSize(this.width, level)
    const lh = levelSize(this.height, level)
    const right = tx === Math.ceil(lw / TILE) - 1 ? APRON : 0
    const bottom = ty === Math.ceil(lh / TILE) - 1 ? APRON : 0
    if (right === 0 && bottom === 0) return image
    const cw = Math.min(TILE, lw - tx * TILE) * k
    const ch = Math.min(TILE, lh - ty * TILE) * k
    if (image === this.#blank) {
      if (this.#padBlank?.width !== cw + right || this.#padBlank.height !== ch + bottom) this.#padBlank = new ImageData(cw + right, ch + bottom)
      return this.#padBlank
    }
    return new ImageData(extend(image.data, image.width, image.height, cw, ch, cw + right, ch + bottom), cw + right, ch + bottom)
  }

  #empty(k: number): ImageData {
    const side = TILE * k
    if (this.#blank?.width !== side) this.#blank = new ImageData(side, side)
    return this.#blank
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

  #damageDabs(style: StrokeStyle, dabs: readonly number[], from: number): void {
    const r = Math.max(style.size / 2, 0.5) + 1
    let x0 = Infinity
    let y0 = Infinity
    let x1 = -Infinity
    let y1 = -Infinity
    for (let i = from - (from % 2); i < dabs.length; i += 2) {
      x0 = Math.min(x0, dabs[i]!)
      y0 = Math.min(y0, dabs[i + 1]!)
      x1 = Math.max(x1, dabs[i]!)
      y1 = Math.max(y1, dabs[i + 1]!)
    }
    if (x1 >= x0) this.#damage.push({ x: x0 - r, y: y0 - r, w: x1 - x0 + 2 * r, h: y1 - y0 + 2 * r })
  }

  #pruneStrokes(): void {
    const now = performance.now()
    const keep: PendingStroke[] = []
    for (const p of this.#pending) {
      if (now - p.ended < STROKE_TIMEOUT_MS && !(p.awaiting !== Infinity && this.#refreshed(p.rect, p.awaiting))) keep.push(p)
      else this.#damageDabs(p.style, p.dabs, 0)
    }
    this.#pending = keep
    if (this.#pending.length > 0 && !this.#retry) {
      this.#retry = setTimeout(() => {
        this.#retry = null
        this.#onLoaded()
      }, 100)
    }
  }

  #drawStrokes(ctx: CanvasRenderingContext2D, view: ViewState, within: Box | null): void {
    const strokes = [...this.#pending.map((p) => ({ style: p.style, dabs: p.dabs })), ...(this.#stroke ? [this.#stroke] : [])]
    const s = view.zoom * view.dpr
    for (const { style, dabs } of strokes) {
      if (dabs.length === 0) continue
      const r = Math.max((style.size / 2) * s, 0.5)
      const pad = r / s + 1
      const [cr, cg, cb] = style.target === 'mask' ? [128, 128, 128] : style.tool === 'eraser' ? [255, 255, 255] : style.color
      ctx.globalAlpha = Math.min(1, style.opacity * (style.tool === 'eraser' ? 0.6 : 1))
      ctx.fillStyle = `rgb(${cr}, ${cg}, ${cb})`
      ctx.beginPath()
      for (let i = 0; i < dabs.length; i += 2) {
        if (within && (dabs[i]! < within.x0 - pad || dabs[i]! > within.x1 + pad || dabs[i + 1]! < within.y0 - pad || dabs[i + 1]! > within.y1 + pad)) continue
        const x = view.panX + dabs[i]! * s
        const y = view.panY + dabs[i + 1]! * s
        ctx.moveTo(x + r, y)
        ctx.arc(x, y, r, 0, Math.PI * 2)
      }
      ctx.fill()
      ctx.globalAlpha = 1
    }
  }

  #under(ctx: CanvasRenderingContext2D, box: Box, view: ViewState, background: string, w = 0, h = 0): void {
    const boards = view.artboards
    if (!boards?.length) {
      this.#checker(ctx, box, view)
      return
    }
    ctx.fillStyle = background
    ctx.fillRect(box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0)
    const s = view.zoom * view.dpr
    for (const r of boards) {
      if (isTransformed(view)) {
        ctx.save()
        applyViewRotation(ctx, view, w, h)
        ctx.beginPath()
        ctx.rect(view.panX + r.x * s, view.panY + r.y * s, r.w * s, r.h * s)
        ctx.clip()
        ctx.setTransform(1, 0, 0, 1, 0, 0)
        this.#checker(ctx, box, view)
        ctx.restore()
        continue
      }
      const [x0, x1] = centres(view.panX + r.x * s, view.panX + (r.x + r.w) * s)
      const [y0, y1] = centres(view.panY + r.y * s, view.panY + (r.y + r.h) * s)
      const inside = intersectBox(box, { x0, y0, x1, y1 })
      if (inside) this.#checker(ctx, inside, view)
    }
  }

  #checker(ctx: CanvasRenderingContext2D, box: Box, view: ViewState): void {
    const bw = box.x1 - box.x0
    const bh = box.y1 - box.y0
    if (view.checker.cell <= 0) {
      const v = Math.round(view.checker.light * 255)
      ctx.fillStyle = `rgb(${v},${v},${v})`
      ctx.fillRect(box.x0, box.y0, bw, bh)
      return
    }
    const source = this.#checkerSource(view)
    if (source) ctx.drawImage(source, box.x0, box.y0, bw, bh, box.x0, box.y0, bw, bh)
  }

  #checkerSource(view: ViewState): HTMLCanvasElement | null {
    const w = this.#canvas?.width ?? 0
    const h = this.#canvas?.height ?? 0
    if (w <= 0 || h <= 0) return null
    const cell = Math.max(1, Math.round(view.checker.cell * view.dpr))
    const light = Math.round(view.checker.light * 255)
    const dark = Math.round(view.checker.dark * 255)
    const key = [w, h, cell, light, dark].join()
    if (checkerTile?.key === key) return checkerTile.canvas
    const canvas = checkerTile?.canvas ?? document.createElement('canvas')
    canvas.width = w
    canvas.height = h
    const image = new ImageData(w, h)
    const px = new Uint32Array(image.data.buffer)
    const grey = (v: number) => (0xff000000 | (v << 16) | (v << 8) | v) >>> 0
    const rows = [0, 1].map((phase) => Uint32Array.from({ length: w }, (_, x) => grey(((Math.floor(x / cell) + phase) & 1) === 0 ? light : dark)))
    for (let y = 0; y < h; y++) px.set(rows[Math.floor(y / cell) & 1]!, y * w)
    canvas.getContext('2d')?.putImageData(image, 0, 0)
    checkerTile = { key, canvas }
    return canvas
  }

  #ants(rect: Rect, bytes: Uint8Array): { canvas: HTMLCanvasElement; scale: number } {
    const scale = Math.min(1, ANTS_MAX / Math.max(rect.w, rect.h))
    const w = Math.max(1, Math.round(rect.w * scale))
    const h = Math.max(1, Math.round(rect.h * scale))
    const inside = (x: number, y: number) => {
      if (x < 0 || y < 0 || x >= w || y >= h) return false
      const sx = Math.min(rect.w - 1, Math.floor(x / scale))
      const sy = Math.min(rect.h - 1, Math.floor(y / scale))
      return bytes[sy * rect.w + sx]! >= 128
    }
    const image = new ImageData(w + 2, h + 2)
    for (let y = -1; y <= h; y++) {
      for (let x = -1; x <= w; x++) {
        const here = inside(x, y)
        if (here === inside(x + 1, y) && here === inside(x, y + 1) && here === inside(x + 1, y + 1)) continue
        const o = ((y + 1) * (w + 2) + (x + 1)) * 4
        const v = ((Math.floor((x + y) / 4) & 1) === 0) ? 0 : 255
        image.data[o] = v
        image.data[o + 1] = v
        image.data[o + 2] = v
        image.data[o + 3] = 255
      }
    }
    const canvas = document.createElement('canvas')
    canvas.width = w + 2
    canvas.height = h + 2
    canvas.getContext('2d')?.putImageData(image, 0, 0)
    return { canvas, scale }
  }

  #drawSelection(ctx: CanvasRenderingContext2D, view: ViewState): void {
    const sel = this.#selection
    if (!sel || view.hideSelection) return
    const s = view.zoom * view.dpr
    const [ox, oy] = view.selectionOffset
    ctx.imageSmoothingEnabled = false
    const fwd = view.selectionInverse ? invert(view.selectionInverse as Affine) : null
    if (fwd) {
      ctx.save()
      ctx.transform(s, 0, 0, s, view.panX, view.panY)
      ctx.transform(fwd[0], fwd[1], fwd[2], fwd[3], fwd[4], fwd[5])
      ctx.drawImage(sel.canvas, sel.rect.x - 1 / sel.scale, sel.rect.y - 1 / sel.scale, sel.canvas.width / sel.scale, sel.canvas.height / sel.scale)
      ctx.restore()
      return
    }
    const x = view.panX + (sel.rect.x + ox - 1 / sel.scale) * s
    const y = view.panY + (sel.rect.y + oy - 1 / sel.scale) * s
    ctx.drawImage(sel.canvas, x, y, (sel.canvas.width / sel.scale) * s, (sel.canvas.height / sel.scale) * s)
  }

  #drawCursor(ctx: CanvasRenderingContext2D, view: ViewState, ox: number, oy: number): void {
    ctx.setTransform(1, 0, 0, 1, -ox, -oy)
    ctx.lineWidth = view.dpr
    if (view.cursor) {
      const r = Math.max(view.cursor.radius * view.zoom * view.dpr, 2 * view.dpr)
      ctx.strokeStyle = 'rgba(0, 0, 0, 0.6)'
      ctx.beginPath()
      ctx.arc(view.cursor.x, view.cursor.y, r + view.dpr, 0, Math.PI * 2)
      ctx.stroke()
      ctx.strokeStyle = '#ffffff'
      ctx.beginPath()
      ctx.arc(view.cursor.x, view.cursor.y, r, 0, Math.PI * 2)
      ctx.stroke()
    }
    if (view.line) {
      ctx.strokeStyle = '#ffffff'
      ctx.beginPath()
      ctx.moveTo(view.line.x0, view.line.y0)
      ctx.lineTo(view.line.x1, view.line.y1)
      ctx.stroke()
    }
  }
}

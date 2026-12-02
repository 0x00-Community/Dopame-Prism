import { MAX_LEVEL, TILE, type ViewState } from '../../model/display.ts'
import { intersectBox, type Box } from './damage.ts'
import { extend, upscale } from './upscale.ts'
import { chunkAt, type ChunkRect } from './plane.ts'

const PLANE_SIDE = 8192
const CHUNK = 1024
const APRON = 4

export interface Tile {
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

export interface TileRange {
  readonly tx0: number
  readonly ty0: number
  readonly tx1: number
  readonly ty1: number
}

export function levelSize(size: number, level: number): number {
  return Math.ceil(size / 2 ** level)
}

export function fits(range: TileRange | null, k: number): boolean {
  return !range || ((range.tx1 - range.tx0) * TILE * k <= PLANE_SIDE && (range.ty1 - range.ty0) * TILE * k <= PLANE_SIDE)
}

export class ChunkPlane {
  readonly #width: number
  readonly #height: number
  readonly #tiles: ReadonlyMap<string, Tile>
  readonly #frame: () => number
  #sharp = new Map<string, { tile: Tile; k: number; image: ImageData; used: number }>()
  #plane: Plane | null = null
  #spare: HTMLCanvasElement[] = []
  #blank: ImageData | null = null
  #padBlank: ImageData | null = null

  constructor(width: number, height: number, tiles: ReadonlyMap<string, Tile>, frame: () => number) {
    this.#width = width
    this.#height = height
    this.#tiles = tiles
    this.#frame = frame
  }

  get memoryBytes(): number {
    return [...(this.#plane?.chunks.values() ?? [])].reduce((sum, c) => sum + c.canvas.width * c.canvas.height * 4, 0)
  }

  touch(key: string): void {
    const sharp = this.#sharp.get(key)
    if (sharp) sharp.used = this.#frame()
  }

  evict(): void {
    for (const [tileKey, entry] of this.#sharp) if (entry.used !== this.#frame()) this.#sharp.delete(tileKey)
  }

  destroy(): void {
    this.#sharp.clear()
    for (const c of this.#plane?.chunks.values() ?? []) {
      c.canvas.width = 0
      c.canvas.height = 0
    }
    this.#plane = null
  }

  draw(ctx: CanvasRenderingContext2D, view: ViewState, area: Box, doc: Box | null, level: number): void {
    const plane = this.#plane
    if (!plane || plane.level !== level) return
    const u = (2 ** plane.level * view.zoom * view.dpr) / plane.k
    const chunks = [...plane.chunks.values()].filter((c) => c.used === this.#frame()).sort((a, b) => a.j - b.j || a.i - b.i)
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

  sync(range: TileRange | null, level: number, k: number): void {
    if (!range || range.tx1 <= range.tx0 || range.ty1 <= range.ty0) return
    const lw = levelSize(this.#width, level)
    const lh = levelSize(this.#height, level)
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
        c.used = this.#frame()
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
        const parent = tile ? null : this.parent(level, tx, ty)
        const token = tile ?? parent?.tile ?? null
        if (c.slots.has(slot) && c.slots.get(slot) === token) continue
        const image = tile ? this.#scaled(`${level}:${tx}:${ty}`, tile, k) : parent ? parent.image(k) : c.slots.get(slot) ? this.#empty(k) : null
        if (image) c.canvas.getContext('2d')?.putImageData(this.#edged(image, level, k, tx, ty), tx * side - c.x0, ty * side - c.y0)
        c.slots.set(slot, token)
      }
    }
  }

  parent(level: number, tx: number, ty: number): { tile: Tile; image: (k: number) => ImageData } | null {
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
      hit.used = this.#frame()
      return hit.image
    }
    const image = new ImageData(upscale(tile.image.data, tile.w, tile.h, k), tile.w * k, tile.h * k)
    this.#sharp.set(key, { tile, k, image, used: this.#frame() })
    return image
  }

  #edged(image: ImageData, level: number, k: number, tx: number, ty: number): ImageData {
    const lw = levelSize(this.#width, level)
    const lh = levelSize(this.#height, level)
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
}

import type { Rect } from '../../model/types.ts'
import { fillPixels } from '../../model/tileReply.ts'
import { TILE } from '../../model/display.ts'
import { cellOf, LEVELS, levelGeometry, levelRect, MISSING, PAGES_PER_SHEET, tilesOf, type LevelGeometry, type TileSpan } from './atlasGeometry.ts'
import { PagePool, type Grant } from './pagePool.ts'

export class PageAtlas {
  readonly device: GPUDevice
  readonly fill: number
  readonly geometry: LevelGeometry
  readonly pools: readonly [PagePool, PagePool]
  readonly #width: number
  readonly #height: number
  readonly #srcBpp: number
  table: GPUBuffer
  frame = 1
  evictions = 0
  #slots: number
  #cpu: Uint32Array<ArrayBuffer>
  #dirty = true
  readonly #pinned = new Set<number>()

  constructor(device: GPUDevice, width: number, height: number, format: 'rgba8unorm' | 'r8unorm', fill: number, usage: number, slots: number, grant: Grant) {
    this.device = device
    this.fill = fill
    this.#width = width
    this.#height = height
    this.#srcBpp = format === 'rgba8unorm' ? 4 : 1
    this.geometry = levelGeometry(width, height)
    this.pools = [
      new PagePool(device, format, fill, usage, grant),
      new PagePool(device, 'rgba8unorm', fill, GPUTextureUsage.STORAGE_BINDING, grant),
    ]
    this.#slots = slots
    this.#cpu = new Uint32Array(Math.max(1, slots * this.geometry.stride))
    this.table = this.#createTable(this.#cpu.length)
  }

  get bpp(): number {
    return this.#srcBpp
  }

  get pagesInUse(): number {
    return this.pools[0].inUse
  }

  get levelPagesInUse(): number {
    return this.pools[1].inUse
  }

  get bytes(): number {
    return this.pools[0].bytes + this.pools[1].bytes + this.table.size
  }

  get texture(): GPUTexture {
    return this.pools[0].texture
  }

  get levelTexture(): GPUTexture {
    return this.pools[1].texture
  }

  #createTable(entries: number): GPUBuffer {
    return this.device.createBuffer({ label: 'page table', size: entries * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST })
  }

  #pool(level: number): PagePool {
    return this.pools[level === 0 ? 0 : 1]
  }

  #dims(level: number): [number, number] {
    return [this.geometry.width[level]!, this.geometry.height[level]!]
  }

  index(slot: number, level: number, tx: number, ty: number): number {
    return slot * this.geometry.stride + this.geometry.offset[level]! + ty * this.geometry.tilesX[level]! + tx
  }

  growSlots(slots: number): void {
    if (slots <= this.#slots) return
    const next = new Uint32Array(slots * this.geometry.stride)
    next.set(this.#cpu)
    this.#cpu = next
    this.#slots = slots
    this.table.destroy()
    this.table = this.#createTable(next.length)
    this.#dirty = true
  }

  entry(slot: number, level: number, tx: number, ty: number): number {
    return this.#cpu[this.index(slot, level, tx, ty)]!
  }

  page(slot: number, tx: number, ty: number, level = 0): number {
    const e = this.entry(slot, level, tx, ty)
    return e === 0 || e === MISSING ? 0 : e
  }

  #evict(level: number, needed: number): void {
    const pool = this.#pool(level)
    const candidates: number[] = []
    for (let page = 0; page < pool.owner.length; page++) {
      const owner = pool.owner[page]!
      if (owner < 0 || pool.used[page]! >= this.frame || this.#pinned.has(owner)) continue
      candidates.push(page)
    }
    candidates.sort((a, b) => pool.used[a]! - pool.used[b]!)
    for (const page of candidates.slice(0, needed)) {
      this.#cpu[pool.owner[page]!] = MISSING
      pool.release(page)
      this.evictions++
    }
    if (candidates.length) this.#dirty = true
  }

  #release(level: number, e: number): void {
    const pool = this.#pool(level)
    if (!pool.unref(e - 1)) pool.release(e - 1)
  }

  #sharedAt(level: number, e: number): boolean {
    return e !== 0 && e !== MISSING && this.#pool(level).sharedKey(e - 1) !== undefined
  }

  #full(level: number, tx: number, ty: number): boolean {
    const [w, h] = this.#dims(level)
    return (tx + 1) * TILE <= w && (ty + 1) * TILE <= h
  }

  #isFill(slot: number, value: readonly number[]): boolean {
    const fill = this.fillOf(slot)
    return value.every((b) => b === fill)
  }

  #keyOf(level: number, value: readonly number[]): number {
    if (this.#pool(level).bpp === 1) return value[0]!
    const v = value.length === 1 ? [value[0]!, value[0]!, value[0]!, 255] : value
    return (v[0]! | (v[1]! << 8) | (v[2]! << 16) | (v[3]! << 24)) >>> 0
  }

  #shareAt(slot: number, level: number, tx: number, ty: number, value: readonly number[]): void {
    const index = this.index(slot, level, tx, ty)
    const e = this.#cpu[index]!
    if (this.#isFill(slot, value)) {
      if (e !== 0 && e !== MISSING) this.#release(level, e)
      if (e !== 0) {
        this.#cpu[index] = 0
        this.#dirty = true
      }
      return
    }
    const pool = this.#pool(level)
    const key = this.#keyOf(level, value)
    if (e !== 0 && e !== MISSING) {
      if (pool.sharedKey(e - 1) === key) return
      this.#release(level, e)
      this.#cpu[index] = 0
    }
    this.#cpu[index] = pool.share(key, (needed) => this.#evict(level, needed)) + 1
    this.#dirty = true
  }

  #unshare(level: number, index: number): void {
    const e = this.#cpu[index]!
    if (e === 0 || e === MISSING) return
    const pool = this.#pool(level)
    const key = pool.sharedKey(e - 1)
    if (key === undefined) return
    const page = pool.allocate(1, (needed) => this.#evict(level, needed))[0]!
    pool.fillKey([page], key)
    pool.unref(e - 1)
    this.#cpu[index] = page + 1
    pool.owner[page] = index
    pool.used[page] = this.frame
    this.#dirty = true
  }

  unshare(slot: number, rect: Rect, level = 0): void {
    const [w, h] = this.#dims(level)
    for (const t of tilesOf(rect, w, h)) this.#unshare(level, this.index(slot, level, t.tx, t.ty))
  }

  sharedIn(slot: number, rect: Rect, level = 0): boolean {
    const [w, h] = this.#dims(level)
    return tilesOf(rect, w, h).some((t) => this.#sharedAt(level, this.entry(slot, level, t.tx, t.ty)))
  }

  assertPrivate(slot: number, rect: Rect, level = 0): void {
    const [w, h] = this.#dims(level)
    for (const t of tilesOf(rect, w, h)) {
      const e = this.entry(slot, level, t.tx, t.ty)
      if (this.#sharedAt(level, e)) throw new Error(`[gpu] write into shared page ${e - 1} (slot ${slot}, level ${level}, tile ${t.tx},${t.ty})`)
    }
  }

  get sharedPages(): { pages: number; refs: number } {
    return { pages: this.pools[0].sharedPages + this.pools[1].sharedPages, refs: this.pools[0].sharedRefs + this.pools[1].sharedRefs }
  }

  evictable(pool: 0 | 1, keepFrame: number): number[] {
    const p = this.pools[pool]
    const out: number[] = []
    for (let page = 0; page < p.owner.length; page++) {
      const owner = p.owner[page]!
      if (owner >= 0 && p.used[page]! < keepFrame && !this.#pinned.has(owner)) out.push(page)
    }
    return out
  }

  evictPage(pool: 0 | 1, page: number): void {
    const p = this.pools[pool]
    const owner = p.owner[page]!
    if (owner < 0) return
    this.#cpu[owner] = MISSING
    p.release(page)
    this.evictions++
    this.#dirty = true
  }

  compact(): void {
    for (const pool of this.pools) {
      const moves = pool.compact()
      if (moves.size === 0) continue
      const shared = new Map<number, number>()
      for (const [from, to] of moves) {
        const owner = pool.owner[to]!
        if (owner >= 0) this.#cpu[owner] = to + 1
        else shared.set(from + 1, to + 1)
      }
      if (shared.size > 0) {
        const levels = pool === this.pools[0] ? [0] : [1, 2, 3, 4]
        for (let slot = 0; slot < this.#slots; slot++) {
          for (const level of levels) {
            const base = this.index(slot, level, 0, 0)
            const end = base + this.geometry.tilesX[level]! * this.geometry.tilesY[level]!
            for (let i = base; i < end; i++) {
              const e = shared.get(this.#cpu[i]!)
              if (e !== undefined) this.#cpu[i] = e
            }
          }
        }
      }
      this.#dirty = true
    }
  }

  #claim(level: number, indices: readonly number[], fill: readonly boolean[], value = this.fill): void {
    if (indices.length === 0) return
    const pool = this.#pool(level)
    const pages = pool.allocate(indices.length, (needed) => this.#evict(level, needed))
    const toFill: number[] = []
    indices.forEach((index, i) => {
      const page = pages[i]!
      this.#cpu[index] = page + 1
      pool.owner[page] = index
      pool.used[page] = this.frame
      if (fill[i]) toFill.push(page)
    })
    pool.fillPages(toFill, value)
    this.#dirty = true
  }

  ensure(slot: number, rect: Rect, width = this.#width, height = this.#height, level = 0): TileSpan[] {
    const missing: TileSpan[] = []
    const claim: number[] = []
    for (const t of tilesOf(rect, width, height)) {
      const index = this.index(slot, level, t.tx, t.ty)
      const e = this.#cpu[index]!
      if (e === MISSING) missing.push(t)
      else if (e === 0) claim.push(index)
      else if (this.#sharedAt(level, e)) this.#unshare(level, index)
      else this.#pool(level).used[e - 1] = this.frame
    }
    this.#claim(level, claim, claim.map(() => true), this.fillOf(slot))
    return missing
  }

  reserve(pages: number, level = 0): void {
    this.#pool(level).reserve(pages)
  }

  touch(slot: number, level: number, rect: Rect): TileSpan[] {
    const [w, h] = this.#dims(level)
    const missing: TileSpan[] = []
    const pool = this.#pool(level)
    for (const t of tilesOf(rect, w, h)) {
      const e = this.entry(slot, level, t.tx, t.ty)
      if (e === MISSING) missing.push(t)
      else if (e !== 0) pool.used[e - 1] = this.frame
    }
    return missing
  }

  markMissing(slot: number, rect: Rect, bounds: Rect | null, level?: number): void {
    for (let l = 0; l < LEVELS; l++) {
      if (level !== undefined && l !== level) continue
      const [w, h] = this.#dims(l)
      const inside = bounds ? levelRect(bounds, l) : null
      for (const t of tilesOf(levelRect(rect, l), w, h)) {
        const index = this.index(slot, l, t.tx, t.ty)
        const e = this.#cpu[index]!
        if (e !== 0 && e !== MISSING) this.#release(l, e)
        const covered = inside && t.rect.x < inside.x + inside.w && t.rect.y < inside.y + inside.h && t.rect.x + t.rect.w > inside.x && t.rect.y + t.rect.h > inside.y
        this.#cpu[index] = covered ? MISSING : 0
      }
    }
    this.#dirty = true
  }

  pin(slot: number, rect: Rect): void {
    for (const t of tilesOf(rect, this.#width, this.#height)) this.#pinned.add(this.index(slot, 0, t.tx, t.ty))
  }

  unpin(slot: number): void {
    const lo = slot * this.geometry.stride
    const hi = lo + this.geometry.stride
    for (const index of [...this.#pinned]) if (index >= lo && index < hi) this.#pinned.delete(index)
  }

  drop(slot: number, tx: number, ty: number, level = 0): void {
    const index = this.index(slot, level, tx, ty)
    const e = this.#cpu[index]!
    if (e !== 0 && e !== MISSING) this.#release(level, e)
    if (e !== 0) {
      this.#cpu[index] = 0
      this.#dirty = true
    }
  }

  dropSlot(slot: number): void {
    for (let l = 0; l < LEVELS; l++) {
      for (let ty = 0; ty < this.geometry.tilesY[l]!; ty++) for (let tx = 0; tx < this.geometry.tilesX[l]!; tx++) this.drop(slot, tx, ty, l)
    }
    this.unpin(slot)
  }

  readonly #slotFill = new Map<number, number>()

  fillOf(slot: number): number {
    return this.#slotFill.get(slot) ?? this.fill
  }

  setSlotFill(slot: number, value: number): boolean {
    if (this.fillOf(slot) === value) return false
    this.#slotFill.set(slot, value)
    return true
  }

  writeUniform(slot: number, rect: Rect, value: readonly number[], width = this.#width, height = this.#height, level = 0): void {
    const t = tilesOf(rect, width, height)
    const one = t.length === 1 && t[0]!.rect.w === TILE && t[0]!.rect.h === TILE ? t[0]! : null
    if (one && this.#full(level, one.tx, one.ty)) {
      this.#shareAt(slot, level, one.tx, one.ty, value)
      return
    }
    const bytes = new Uint8Array(rect.w * rect.h * this.#srcBpp)
    fillPixels(bytes, rect, rect, value)
    this.write(slot, rect, bytes, rect.w * this.#srcBpp, width, height, level)
  }

  write(slot: number, rect: Rect, data: Uint8Array, stride: number, width = this.#width, height = this.#height, level = 0): void {
    const pool = this.#pool(level)
    const fill = this.fillOf(slot)
    const writes: Array<{ t: TileSpan; offset: number }> = []
    const claims: number[] = []
    const fills: boolean[] = []
    for (const t of tilesOf(rect, width, height)) {
      const offset = (t.rect.y - rect.y) * stride + (t.rect.x - rect.x) * this.#srcBpp
      const full = t.rect.w === TILE && t.rect.h === TILE
      const index = this.index(slot, level, t.tx, t.ty)
      let e = this.#cpu[index]!
      const value = uniformAt(data, offset, stride, t.rect.w, t.rect.h, this.#srcBpp)
      if (value && value.every((b) => b === fill) && (full || e === 0)) {
        if (full) this.drop(slot, t.tx, t.ty, level)
        continue
      }
      if (value && full && this.#full(level, t.tx, t.ty)) {
        this.#shareAt(slot, level, t.tx, t.ty, value)
        continue
      }
      if (this.#sharedAt(level, e)) {
        if (full) {
          this.#release(level, e)
          this.#cpu[index] = 0
          this.#dirty = true
        } else this.#unshare(level, index)
        e = this.#cpu[index]!
      }
      if (e === 0 || e === MISSING) {
        claims.push(index)
        fills.push(!full)
      } else pool.used[e - 1] = this.frame
      writes.push({ t, offset })
    }
    this.#claim(level, claims, fills, fill)
    const queue = this.device.queue
    for (const { t, offset } of writes) {
      const c = cellOf(this.page(slot, t.tx, t.ty, level) - 1)
      const origin = { x: c.x + (t.rect.x - t.tx * TILE), y: c.y + (t.rect.y - t.ty * TILE), z: c.sheet }
      if (pool.bpp === this.#srcBpp) {
        queue.writeTexture({ texture: pool.texture, origin }, data as Uint8Array<ArrayBuffer>, { offset, bytesPerRow: stride, rowsPerImage: t.rect.h }, { width: t.rect.w, height: t.rect.h })
      } else {
        const wide = new Uint8Array(t.rect.w * t.rect.h * 4)
        for (let y = 0; y < t.rect.h; y++) {
          for (let x = 0; x < t.rect.w; x++) {
            const v = data[offset + y * stride + x]!
            const o = (y * t.rect.w + x) * 4
            wide[o] = v
            wide[o + 1] = v
            wide[o + 2] = v
            wide[o + 3] = 255
          }
        }
        queue.writeTexture({ texture: pool.texture, origin }, wide, { bytesPerRow: t.rect.w * 4, rowsPerImage: t.rect.h }, { width: t.rect.w, height: t.rect.h })
      }
    }
  }

  #levelValue(key: number): number[] {
    if (this.pools[0].bpp === 1) return [key]
    const v = [key & 255, (key >>> 8) & 255, (key >>> 16) & 255, key >>> 24]
    return v[3] === 0 ? [0, 0, 0, 0] : v
  }

  claimLevel(slot: number, level: number, rect: Rect): TileSpan[] {
    const [w, h] = this.#dims(level)
    const claim: number[] = []
    const ready: TileSpan[] = []
    const n = 2 ** level
    const [w0, h0] = this.#dims(0)
    const tiles0x = Math.ceil(w0 / TILE)
    const tiles0y = Math.ceil(h0 / TILE)
    const base = this.pools[0]
    for (const t of tilesOf(rect, w, h)) {
      const index = this.index(slot, level, t.tx, t.ty)
      if (this.#cpu[index]! === MISSING) continue
      let stored = false
      let missing = false
      let empty = false
      let key: number | null | undefined
      for (let sy = t.ty * n; sy < Math.min(tiles0y, (t.ty + 1) * n); sy++) {
        for (let sx = t.tx * n; sx < Math.min(tiles0x, (t.tx + 1) * n); sx++) {
          const s = this.#cpu[this.index(slot, 0, sx, sy)]!
          if (s === MISSING) missing = true
          else if (s === 0) empty = true
          else {
            stored = true
            const k = base.sharedKey(s - 1)
            key = key === undefined ? (k ?? null) : key === k ? key : null
          }
        }
      }
      if (!stored) {
        if (!missing) this.drop(slot, t.tx, t.ty, level)
        continue
      }
      if (!missing && !empty && key !== undefined && key !== null && this.#full(level, t.tx, t.ty)) {
        this.#shareAt(slot, level, t.tx, t.ty, this.#levelValue(key))
        continue
      }
      if (this.#sharedAt(level, this.#cpu[index]!)) this.#unshare(level, index)
      if (this.#cpu[index]! === 0) claim.push(index)
      ready.push(t)
    }
    this.#claim(level, claim, claim.map(() => true), this.fillOf(slot))
    return ready
  }

  copyOut(slot: number, rect: Rect, width: number, height: number, sink: (src: GPUTexelCopyTextureInfo, at: { x: number; y: number }, size: { width: number; height: number }) => void): Rect[] {
    const absent: Rect[] = []
    for (const t of tilesOf(rect, width, height)) {
      const p = this.page(slot, t.tx, t.ty)
      if (p === 0) {
        absent.push(t.rect)
        continue
      }
      const c = cellOf(p - 1)
      sink({ texture: this.pools[0].texture, origin: { x: c.x + (t.rect.x - t.tx * TILE), y: c.y + (t.rect.y - t.ty * TILE), z: c.sheet } }, { x: t.rect.x - rect.x, y: t.rect.y - rect.y }, { width: t.rect.w, height: t.rect.h })
    }
    return absent
  }

  sync(): void {
    if (!this.#dirty) return
    this.device.queue.writeBuffer(this.table, 0, this.#cpu)
    this.#dirty = false
  }

  destroy(): void {
    this.pools[0].destroy()
    this.pools[1].destroy()
    this.table.destroy()
  }
}

function uniformAt(data: Uint8Array, offset: number, stride: number, w: number, rows: number, bpp: number): number[] | null {
  if (w <= 0 || rows <= 0) return null
  const rowBytes = w * bpp
  const aligned = (data.byteOffset + offset) % 4 === 0 && stride % 4 === 0 && rowBytes % 4 === 0
  const first = [...data.subarray(offset, offset + bpp)]
  if (aligned) {
    const words = new Uint32Array(data.buffer, 0, Math.floor((data.byteOffset + data.byteLength) / 4))
    const base = (data.byteOffset + offset) / 4
    const word = words[base]!
    if (bpp === 1 && word !== (first[0]! * 0x01010101) >>> 0) return null
    for (let y = 0; y < rows; y++) {
      const start = base + (y * stride) / 4
      for (let i = start; i < start + rowBytes / 4; i++) if (words[i] !== word) return null
    }
    return first
  }
  for (let y = 0; y < rows; y++) {
    const start = offset + y * stride
    for (let i = 0; i < rowBytes; i++) if (data[start + i] !== first[i % bpp]) return null
  }
  return first
}

export function atlasBytes(atlases: readonly PageAtlas[]): number {
  return atlases.reduce((n, a) => n + a.pools[0].bytes + a.pools[1].bytes, 0)
}

export function pinnedBytes(atlases: readonly PageAtlas[], keepFrame: number): number {
  let bytes = 0
  for (const a of atlases) {
    for (const i of [0, 1] as const) {
      const pool = a.pools[i]
      const fixed = pool.inUse - a.evictable(i, keepFrame).length
      bytes += Math.ceil(fixed / PAGES_PER_SHEET) * pool.sheetBytes
    }
  }
  return bytes
}

export function shrinkAtlases(atlases: readonly PageAtlas[], target: number, keepFrame: number): { evicted: number; bytes: number } {
  const pools = atlases.flatMap((atlas) => ([0, 1] as const).map((i) => ({ atlas, i, pool: atlas.pools[i], live: atlas.pools[i].inUse })))
  const total = () => pools.reduce((n, p) => n + Math.ceil(p.live / PAGES_PER_SHEET) * p.pool.sheetBytes, 0)
  const candidates = pools.flatMap((p) => p.atlas.evictable(p.i, keepFrame).map((page) => ({ p, page, used: p.pool.used[page]! })))
  candidates.sort((a, b) => a.used - b.used)
  let bytes = total()
  let evicted = 0
  for (const c of candidates) {
    if (bytes <= target) break
    c.p.atlas.evictPage(c.p.i, c.page)
    c.p.live--
    evicted++
    if (c.p.live % PAGES_PER_SHEET === 0) bytes = total()
  }
  for (const atlas of atlases) atlas.compact()
  return { evicted, bytes: atlasBytes(atlases) }
}

import type { Rect } from '../../model/types.ts'
import { MAX_LEVEL, TILE } from '../../model/display.ts'

export const SHEET = 2048
export const CELLS = SHEET / TILE
export const PAGES_PER_SHEET = CELLS * CELLS
export const LEVELS = MAX_LEVEL + 1
export const MISSING = 0xffffffff

export interface TileSpan {
  readonly tx: number
  readonly ty: number
  readonly rect: Rect
}

export interface LevelGeometry {
  readonly width: readonly number[]
  readonly height: readonly number[]
  readonly tilesX: readonly number[]
  readonly tilesY: readonly number[]
  readonly offset: readonly number[]
  readonly stride: number
}

export function levelGeometry(width: number, height: number): LevelGeometry {
  const w: number[] = []
  const h: number[] = []
  const tx: number[] = []
  const ty: number[] = []
  const offset: number[] = []
  let at = 0
  for (let level = 0; level < LEVELS; level++) {
    const n = 2 ** level
    w.push(Math.ceil(width / n))
    h.push(Math.ceil(height / n))
    tx.push(Math.ceil(w[level]! / TILE))
    ty.push(Math.ceil(h[level]! / TILE))
    offset.push(at)
    at += tx[level]! * ty[level]!
  }
  return { width: w, height: h, tilesX: tx, tilesY: ty, offset, stride: at }
}

export function tilesOf(rect: Rect, width: number, height: number): TileSpan[] {
  const out: TileSpan[] = []
  const x0 = Math.max(0, rect.x)
  const y0 = Math.max(0, rect.y)
  const x1 = Math.min(width, rect.x + rect.w)
  const y1 = Math.min(height, rect.y + rect.h)
  if (x1 <= x0 || y1 <= y0) return out
  for (let ty = Math.floor(y0 / TILE); ty * TILE < y1; ty++) {
    for (let tx = Math.floor(x0 / TILE); tx * TILE < x1; tx++) {
      const x = Math.max(x0, tx * TILE)
      const y = Math.max(y0, ty * TILE)
      out.push({ tx, ty, rect: { x, y, w: Math.min(x1, (tx + 1) * TILE) - x, h: Math.min(y1, (ty + 1) * TILE) - y } })
    }
  }
  return out
}

export function cellOf(page: number): { x: number; y: number; sheet: number } {
  const cell = page % PAGES_PER_SHEET
  return { x: (cell % CELLS) * TILE, y: Math.floor(cell / CELLS) * TILE, sheet: Math.floor(page / PAGES_PER_SHEET) }
}

export function levelRect(rect: Rect, level: number): Rect {
  const n = 2 ** level
  const x = Math.floor(rect.x / n)
  const y = Math.floor(rect.y / n)
  return { x, y, w: Math.ceil((rect.x + rect.w) / n) - x, h: Math.ceil((rect.y + rect.h) / n) - y }
}

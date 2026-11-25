import type { Rect } from './types.ts'

export const READ_TILE = 256

export type UniformMark = number | readonly number[] | null

export interface TileReply {
  readonly rect: Rect
  readonly uniform?: readonly UniformMark[]
}

export interface UniformPage {
  readonly uniform: readonly number[]
}

export type PageData = Uint8Array | UniformPage

export function isUniformPage(data: PageData): data is UniformPage {
  return !(data instanceof Uint8Array)
}

export function readPieces(rect: Rect): Rect[] {
  const out: Rect[] = []
  for (let y = rect.y; y < rect.y + rect.h; ) {
    const y1 = Math.min(rect.y + rect.h, (Math.floor(y / READ_TILE) + 1) * READ_TILE)
    for (let x = rect.x; x < rect.x + rect.w; ) {
      const x1 = Math.min(rect.x + rect.w, (Math.floor(x / READ_TILE) + 1) * READ_TILE)
      out.push({ x, y, w: x1 - x, h: y1 - y })
      x = x1
    }
    y = y1
  }
  return out
}

function markValue(mark: UniformMark | undefined, bpp: number): number[] | null {
  if (mark === null || mark === undefined) return null
  return typeof mark === 'number' ? [mark] : mark.slice(0, bpp)
}

export function wholeUniform(reply: TileReply, bpp: number): number[] | null {
  const marks = reply.uniform
  if (!marks || marks.length === 0) return null
  const first = markValue(marks[0], bpp)
  if (!first) return null
  for (const mark of marks) {
    const v = markValue(mark, bpp)
    if (!v || v.some((b, i) => b !== first[i])) return null
  }
  return first
}

export function fillPixels(out: Uint8Array, rect: Rect, at: Rect, value: readonly number[]): void {
  const bpp = value.length
  if (bpp === 4) {
    const word = (value[0]! | (value[1]! << 8) | (value[2]! << 16) | (value[3]! << 24)) >>> 0
    for (let y = 0; y < at.h; y++) new Uint32Array(out.buffer, out.byteOffset + ((at.y - rect.y + y) * rect.w + (at.x - rect.x)) * 4, at.w).fill(word)
    return
  }
  for (let y = 0; y < at.h; y++) {
    const o = ((at.y - rect.y + y) * rect.w + (at.x - rect.x)) * bpp
    out.fill(value[0]!, o, o + at.w * bpp)
  }
}

export function pageBytes(data: PageData, w: number, h: number): Uint8Array {
  if (!isUniformPage(data)) return data
  const rect = { x: 0, y: 0, w, h }
  const out = new Uint8Array(w * h * data.uniform.length)
  fillPixels(out, rect, rect, data.uniform)
  return out
}

export function expandTiles(reply: TileReply, bin: Uint8Array, bpp: number): Uint8Array {
  const marks = reply.uniform
  if (!marks) return bin
  const rect = reply.rect
  const out = new Uint8Array(rect.w * rect.h * bpp)
  let at = 0
  readPieces(rect).forEach((piece, i) => {
    const value = markValue(marks[i], bpp)
    if (value) {
      fillPixels(out, rect, piece, value)
      return
    }
    const rowBytes = piece.w * bpp
    for (let y = 0; y < piece.h; y++) out.set(bin.subarray(at + y * rowBytes, at + (y + 1) * rowBytes), ((piece.y - rect.y + y) * rect.w + (piece.x - rect.x)) * bpp)
    at += rowBytes * piece.h
  })
  return out
}

export function tileData(reply: TileReply, bin: Uint8Array, bpp: number): PageData {
  const uniform = wholeUniform(reply, bpp)
  return uniform ? { uniform } : expandTiles(reply, bin, bpp)
}

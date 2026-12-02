import type { DocumentSession } from './session.ts'
import { perf } from '../platform/perf.ts'
import type { Rect } from '../model/types.ts'
import { TILE } from '../model/display.ts'
import { snapPoint, trace, wireSettings, type EdgeField, type FieldSource, type Point, type TraceResult } from '../model/liveWire.ts'

const MAX_TILES = 256
const CONCURRENCY = 4

interface EdgeCache {
  readonly doc: string
  readonly revision: number
  readonly tiles: Map<number, Uint8Array>
  readonly pending: Map<number, number>
  readonly queue: number[]
  inFlight: number
}

let cache: EdgeCache | null = null
let listener: (() => void) | null = null

const keyOf = (tx: number, ty: number): number => ty * 65536 + tx

function tileRect(doc: DocumentSession, tx: number, ty: number): Rect {
  const x = tx * TILE
  const y = ty * TILE
  return { x, y, w: Math.min(TILE, doc.snapshot.width - x), h: Math.min(TILE, doc.snapshot.height - y) }
}

function cacheFor(doc: DocumentSession): EdgeCache {
  if (cache && cache.doc === doc.id && cache.revision === doc.snapshot.revision) return cache
  const fresh = cache?.doc !== doc.id
  cache = { doc: doc.id, revision: doc.snapshot.revision, tiles: new Map(), pending: new Map(), queue: [], inFlight: 0 }
  if (fresh) doc.own(() => dropEdges(doc.id))
  return cache
}

function tilesOf(doc: DocumentSession, rect: Rect): [number, number][] {
  const x0 = Math.max(0, Math.floor(rect.x / TILE))
  const y0 = Math.max(0, Math.floor(rect.y / TILE))
  const x1 = Math.min(Math.ceil(doc.snapshot.width / TILE), Math.ceil((rect.x + rect.w) / TILE))
  const y1 = Math.min(Math.ceil(doc.snapshot.height / TILE), Math.ceil((rect.y + rect.h) / TILE))
  const out: [number, number][] = []
  for (let ty = y0; ty < y1; ty++) for (let tx = x0; tx < x1; tx++) out.push([tx, ty])
  return out
}

function pump(doc: DocumentSession, c: EdgeCache): void {
  while (c.inFlight < CONCURRENCY && c.queue.length > 0) {
    const key = c.queue.shift()!
    const tx = key % 65536
    const ty = Math.floor(key / 65536)
    c.inFlight++
    const sent = performance.now()
    doc
      .readEdges(tileRect(doc, tx, ty))
      .then((bytes) => {
        if (cache !== c) return
        const now = performance.now()
        perf.span('edges', 'tile', now - (c.pending.get(key) ?? sent), { rpc: +(now - sent).toFixed(1), queued: c.queue.length, inFlight: c.inFlight })
        c.tiles.set(key, bytes)
        while (c.tiles.size > MAX_TILES) c.tiles.delete(c.tiles.keys().next().value!)
        listener?.()
      })
      .catch((error: unknown) => console.log(`[editor] edges.read ${tx},${ty}: ${String(error)}`))
      .finally(() => {
        c.pending.delete(key)
        c.inFlight--
        if (cache === c) pump(doc, c)
      })
  }
}

export function prefetchEdges(doc: DocumentSession, rect: Rect, urgent = false): void {
  const c = cacheFor(doc)
  const first: number[] = []
  for (const [tx, ty] of tilesOf(doc, rect)) {
    const key = keyOf(tx, ty)
    if (c.tiles.has(key)) continue
    if (c.pending.has(key)) {
      const at = urgent ? c.queue.indexOf(key) : -1
      if (at >= 0) first.push(...c.queue.splice(at, 1))
      continue
    }
    c.pending.set(key, performance.now())
    if (urgent) first.push(key)
    else c.queue.push(key)
  }
  if (first.length > 0) c.queue.unshift(...first)
  pump(doc, c)
}

function fieldSource(doc: DocumentSession): FieldSource {
  return (rect: Rect): EdgeField | null => {
    const c = cacheFor(doc)
    const tiles = tilesOf(doc, rect)
    const missing = tiles.filter(([tx, ty]) => !c.tiles.has(keyOf(tx, ty))).length
    if (missing > 0) {
      perf.span('edges', 'miss', 0, { tiles: missing, of: tiles.length })
      prefetchEdges(doc, rect, true)
      return null
    }
    const data = new Uint8Array(rect.w * rect.h * 4)
    for (const [tx, ty] of tiles) {
      const tr = tileRect(doc, tx, ty)
      const key = keyOf(tx, ty)
      const bytes = c.tiles.get(key)!
      c.tiles.delete(key)
      c.tiles.set(key, bytes)
      const x0 = Math.max(rect.x, tr.x)
      const x1 = Math.min(rect.x + rect.w, tr.x + tr.w)
      const y0 = Math.max(rect.y, tr.y)
      const y1 = Math.min(rect.y + rect.h, tr.y + tr.h)
      for (let y = y0; y < y1; y++) {
        const from = ((y - tr.y) * tr.w + (x0 - tr.x)) * 4
        data.set(bytes.subarray(from, from + (x1 - x0) * 4), ((y - rect.y) * rect.w + (x0 - rect.x)) * 4)
      }
    }
    return { x: rect.x, y: rect.y, w: rect.w, h: rect.h, data }
  }
}

export function onEdgesArrive(fn: (() => void) | null): void {
  listener = fn
}

export function edgeSnap(doc: DocumentSession, p: Point, width: number, contrast: number): Point {
  return snapPoint(fieldSource(doc), doc.snapshot.width, doc.snapshot.height, p, wireSettings(width, contrast)) ?? p
}

export function edgeTrace(doc: DocumentSession, from: Point, to: Point, guide: readonly number[], width: number, contrast: number): TraceResult {
  return trace(fieldSource(doc), doc.snapshot.width, doc.snapshot.height, from, to, guide, wireSettings(width, contrast))
}

export function dropEdges(docId?: string): void {
  if (docId === undefined || cache?.doc === docId) cache = null
}

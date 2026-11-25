import type { DocumentSession } from './session.ts'

interface EdgeMap {
  readonly doc: string
  readonly scale: number
  readonly w: number
  readonly h: number
  readonly grad: Float32Array
  readonly cost: Float32Array
}

let map: EdgeMap | null = null
let loading: Promise<void> | null = null

export function edgesReady(docId: string): boolean {
  return map?.doc === docId
}

export function loadEdges(doc: DocumentSession, contrast: number): Promise<void> {
  if (loading) return loading
  const W = doc.snapshot.width
  const H = doc.snapshot.height
  let level = 0
  while (level < 4 && (W >> level) * (H >> level) > 4_000_000) level++
  const scale = 2 ** level
  const w = Math.ceil(W / scale)
  const h = Math.ceil(H / scale)
  loading = doc
    .readComposite({ x: 0, y: 0, w, h }, level)
    .then((px) => {
      const lum = new Float32Array(w * h)
      for (let i = 0; i < w * h; i++) lum[i] = 0.299 * px[i * 4]! + 0.587 * px[i * 4 + 1]! + 0.114 * px[i * 4 + 2]!
      const at = (x: number, y: number) => lum[Math.min(h - 1, Math.max(0, y)) * w + Math.min(w - 1, Math.max(0, x))]!
      const grad = new Float32Array(w * h)
      let max = 1e-6
      for (let y = 0; y < h; y++) {
        for (let x = 0; x < w; x++) {
          const gx = at(x + 1, y - 1) + 2 * at(x + 1, y) + at(x + 1, y + 1) - at(x - 1, y - 1) - 2 * at(x - 1, y) - at(x - 1, y + 1)
          const gy = at(x - 1, y + 1) + 2 * at(x, y + 1) + at(x + 1, y + 1) - at(x - 1, y - 1) - 2 * at(x, y - 1) - at(x + 1, y - 1)
          const g = Math.hypot(gx, gy)
          grad[y * w + x] = g
          if (g > max) max = g
        }
      }
      const floor = contrast / 100
      const cost = new Float32Array(w * h)
      for (let i = 0; i < w * h; i++) {
        const g = grad[i]! / max
        grad[i] = g
        cost[i] = g < floor * 0.5 ? 1 : 1 - 0.97 * g
      }
      map = { doc: doc.id, scale, w, h, grad, cost }
      doc.own(() => dropEdges(doc.id))
    })
    .finally(() => {
      loading = null
    })
  return loading
}

export function dropEdges(docId?: string): void {
  if (docId === undefined || map?.doc === docId) map = null
}

export function snapToEdge(x: number, y: number, width: number, contrast: number): [number, number] {
  if (!map) return [x, y]
  const s = map.scale
  const cx = Math.floor(x / s)
  const cy = Math.floor(y / s)
  const r = Math.max(1, Math.round(width / s))
  let best = contrast / 100
  let bx = -1
  let by = -1
  for (let yy = cy - r; yy <= cy + r; yy++) {
    for (let xx = cx - r; xx <= cx + r; xx++) {
      if (xx < 0 || yy < 0 || xx >= map.w || yy >= map.h || (xx - cx) ** 2 + (yy - cy) ** 2 > r * r) continue
      const g = map.grad[yy * map.w + xx]!
      if (g > best) {
        best = g
        bx = xx
        by = yy
      }
    }
  }
  return bx < 0 ? [x, y] : [(bx + 0.5) * s, (by + 0.5) * s]
}

export function liveWire(ax: number, ay: number, bx: number, by: number, pad: number): number[] {
  if (!map) return [bx, by]
  const s = map.scale
  const m = map
  const p0x = Math.min(m.w - 1, Math.max(0, Math.floor(ax / s)))
  const p0y = Math.min(m.h - 1, Math.max(0, Math.floor(ay / s)))
  const p1x = Math.min(m.w - 1, Math.max(0, Math.floor(bx / s)))
  const p1y = Math.min(m.h - 1, Math.max(0, Math.floor(by / s)))
  const margin = Math.max(8, Math.round(pad / s))
  const x0 = Math.max(0, Math.min(p0x, p1x) - margin)
  const y0 = Math.max(0, Math.min(p0y, p1y) - margin)
  const x1 = Math.min(m.w - 1, Math.max(p0x, p1x) + margin)
  const y1 = Math.min(m.h - 1, Math.max(p0y, p1y) + margin)
  const ww = x1 - x0 + 1
  const hh = y1 - y0 + 1
  if (ww * hh > 600_000) return [bx, by]
  const n = ww * hh
  const dist = new Float32Array(n).fill(Infinity)
  const prev = new Int32Array(n).fill(-1)
  const heap = new Int32Array(n * 4)
  const key = new Float32Array(n * 4)
  const done = new Uint8Array(n)
  let size = 0
  let popped = 0
  const push = (i: number, d: number) => {
    let k = size++
    while (k > 0) {
      const p = (k - 1) >> 1
      if (key[p]! <= d) break
      heap[k] = heap[p]!
      key[k] = key[p]!
      k = p
    }
    heap[k] = i
    key[k] = d
  }
  const pop = (): number => {
    const top = heap[0]!
    popped = key[0]!
    size--
    const item = heap[size]!
    const d = key[size]!
    let k = 0
    for (;;) {
      const l = 2 * k + 1
      if (l >= size) break
      const r = l + 1
      const c = r < size && key[r]! < key[l]! ? r : l
      if (key[c]! >= d) break
      heap[k] = heap[c]!
      key[k] = key[c]!
      k = c
    }
    heap[k] = item
    key[k] = d
    return top
  }
  const start = (p0y - y0) * ww + (p0x - x0)
  const goal = (p1y - y0) * ww + (p1x - x0)
  dist[start] = 0
  push(start, 0)
  while (size > 0 && size < heap.length - 8) {
    const i = pop()
    if (done[i] || popped > dist[i]!) continue
    done[i] = 1
    if (i === goal) break
    const ix = i % ww
    const iy = (i / ww) | 0
    const di = dist[i]!
    for (let oy = -1; oy <= 1; oy++) {
      for (let ox = -1; ox <= 1; ox++) {
        if (!ox && !oy) continue
        const nx = ix + ox
        const ny = iy + oy
        if (nx < 0 || ny < 0 || nx >= ww || ny >= hh) continue
        const j = ny * ww + nx
        if (done[j]) continue
        const step = (ox && oy ? Math.SQRT2 : 1) * m.cost[(ny + y0) * m.w + nx + x0]!
        if (di + step < dist[j]!) {
          dist[j] = di + step
          prev[j] = i
          push(j, di + step)
        }
      }
    }
  }
  if (prev[goal] === -1 && goal !== start) return [bx, by]
  const path: number[] = []
  for (let i = goal; i !== -1 && i !== start; i = prev[i]!) path.push(((i % ww) + x0 + 0.5) * s, (((i / ww) | 0) + y0 + 0.5) * s)
  const out: number[] = []
  for (let k = path.length - 2; k >= 0; k -= 2) out.push(path[k]!, path[k + 1]!)
  return out
}

export function pathLength(points: readonly number[], fromX: number, fromY: number): number {
  let len = 0
  let px = fromX
  let py = fromY
  for (let i = 0; i < points.length; i += 2) {
    len += Math.hypot(points[i]! - px, points[i + 1]! - py)
    px = points[i]!
    py = points[i + 1]!
  }
  return len
}

import { mlsMap, pinHandles, type Pin, type PuppetSettings } from './puppet.ts'

export interface Coverage {
  readonly data: Uint8Array
  readonly w: number
  readonly h: number
  readonly scale: number
}

export interface PuppetMesh {
  readonly vx: Float64Array
  readonly vy: Float64Array
  readonly tris: Uint32Array
  readonly start: Uint32Array
  readonly adj: Uint32Array
  readonly spacing: number
  readonly clear: ClearMap
}

export interface ClearMap {
  readonly w: number
  readonly h: number
  readonly scale: number
  readonly near: Int32Array
}

export interface PuppetField {
  readonly gw: number
  readonly gh: number
  readonly d: Float32Array
}

const TARGET_VERTICES = { fewer: 120, normal: 350, more: 1000 } as const

function distance(mask: Uint8Array, w: number, h: number, inside: boolean): Float32Array {
  const d = new Float32Array(w * h)
  for (let i = 0; i < d.length; i++) d[i] = (mask[i] !== 0) === inside ? 0 : 1e9
  const relax = (i: number, j: number, c: number) => {
    if (d[j]! + c < d[i]!) d[i] = d[j]! + c
  }
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = y * w + x
      if (x > 0) relax(i, i - 1, 1)
      if (y > 0) {
        relax(i, i - w, 1)
        if (x > 0) relax(i, i - w - 1, Math.SQRT2)
        if (x < w - 1) relax(i, i - w + 1, Math.SQRT2)
      }
    }
  }
  for (let y = h - 1; y >= 0; y--) {
    for (let x = w - 1; x >= 0; x--) {
      const i = y * w + x
      if (x < w - 1) relax(i, i + 1, 1)
      if (y < h - 1) {
        relax(i, i + w, 1)
        if (x < w - 1) relax(i, i + w + 1, Math.SQRT2)
        if (x > 0) relax(i, i + w - 1, Math.SQRT2)
      }
    }
  }
  return d
}

export function expandedMask(cover: Coverage, expansion: number): Uint8Array {
  const { w, h, scale } = cover
  const mask = new Uint8Array(w * h)
  for (let i = 0; i < mask.length; i++) mask[i] = cover.data[i * 4 + 3]! > 8 ? 1 : 0
  const r = expansion / scale
  if (Math.abs(r) < 1e-6) return mask
  const d = distance(mask, w, h, r > 0)
  const out = new Uint8Array(w * h)
  for (let i = 0; i < out.length; i++) out[i] = r > 0 ? (d[i]! <= r ? 1 : 0) : d[i]! > -r ? 1 : 0
  return out
}

const CLEAR_MARGIN = 3

export function clearMap(cover: Coverage): ClearMap {
  const { w, h, scale } = cover
  const near = new Int32Array(w * h).fill(-1)
  const queue = new Int32Array(w * h)
  const busy = expandedMask(cover, CLEAR_MARGIN * scale)
  let tail = 0
  for (let i = 0; i < w * h; i++) {
    if (!busy[i]) {
      near[i] = i
      queue[tail++] = i
    }
  }
  for (let head = 0; head < tail; head++) {
    const k = queue[head]!
    const x = k % w
    const y = (k - x) / w
    for (let dy = -1; dy <= 1; dy++) {
      for (let dx = -1; dx <= 1; dx++) {
        const nx = x + dx
        const ny = y + dy
        if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue
        const m = ny * w + nx
        if (near[m]! >= 0) continue
        near[m] = near[k]!
        queue[tail++] = m
      }
    }
  }
  return { w, h, scale, near }
}

function isClear(map: ClearMap, x: number, y: number): boolean {
  const i = Math.floor(x / map.scale)
  const j = Math.floor(y / map.scale)
  return i < 0 || j < 0 || i >= map.w || j >= map.h || map.near[j * map.w + i] === j * map.w + i
}

function clearSource(map: ClearMap, x: number, y: number): [number, number] {
  const i = Math.floor(x / map.scale)
  const j = Math.floor(y / map.scale)
  if (i < 0 || j < 0 || i >= map.w || j >= map.h) return [x, y]
  const b = map.near[j * map.w + i]!
  if (b < 0 || b === j * map.w + i) return [x, y]
  return [((b % map.w) + 0.5) * map.scale, (Math.floor(b / map.w) + 0.5) * map.scale]
}

export function buildPuppetMesh(cover: Coverage, settings: PuppetSettings): PuppetMesh | null {
  const { w, h, scale } = cover
  const mask = expandedMask(cover, settings.expansion)
  let count = 0
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      if (!mask[y * w + x]) continue
      count++
      x0 = Math.min(x0, x)
      y0 = Math.min(y0, y)
      x1 = Math.max(x1, x + 1)
      y1 = Math.max(y1, y + 1)
    }
  }
  if (count === 0) return null
  const spacing = Math.max(4, Math.sqrt((count * scale * scale) / TARGET_VERTICES[settings.density]))
  const ox = x0 * scale
  const oy = y0 * scale
  const cw = Math.max(1, Math.ceil(((x1 - x0) * scale) / spacing))
  const ch = Math.max(1, Math.ceil(((y1 - y0) * scale) / spacing))
  const cells = new Uint8Array(cw * ch)
  for (let y = y0; y < y1; y++) {
    for (let x = x0; x < x1; x++) {
      if (!mask[y * w + x]) continue
      const ci = Math.min(cw - 1, Math.floor(((x + 0.5) * scale - ox) / spacing))
      const cj = Math.min(ch - 1, Math.floor(((y + 0.5) * scale - oy) / spacing))
      cells[cj * cw + ci] = 1
    }
  }
  const index = new Int32Array((cw + 1) * (ch + 1)).fill(-1)
  const vx: number[] = []
  const vy: number[] = []
  const vertex = (i: number, j: number) => {
    const k = j * (cw + 1) + i
    if (index[k]! < 0) {
      index[k] = vx.length
      vx.push(ox + i * spacing)
      vy.push(oy + j * spacing)
    }
    return index[k]!
  }
  const tris: number[] = []
  for (let j = 0; j < ch; j++) {
    for (let i = 0; i < cw; i++) {
      if (!cells[j * cw + i]) continue
      const a = vertex(i, j)
      const b = vertex(i + 1, j)
      const c = vertex(i + 1, j + 1)
      const d = vertex(i, j + 1)
      tris.push(a, b, c, a, c, d)
    }
  }
  const lists: Set<number>[] = vx.map(() => new Set())
  for (let t = 0; t < tris.length; t += 3) {
    for (let e = 0; e < 3; e++) {
      const p = tris[t + e]!
      const q = tris[t + ((e + 1) % 3)]!
      lists[p]!.add(q)
      lists[q]!.add(p)
    }
  }
  const start = new Uint32Array(vx.length + 1)
  lists.forEach((l, i) => (start[i + 1] = start[i]! + l.size))
  const adj = new Uint32Array(start[vx.length]!)
  lists.forEach((l, i) => adj.set([...l], start[i]!))
  return { vx: Float64Array.from(vx), vy: Float64Array.from(vy), tris: Uint32Array.from(tris), start, adj, spacing, clear: clearMap(cover) }
}

function barycentric(ax: number, ay: number, bx: number, by: number, cx: number, cy: number, x: number, y: number): [number, number, number] | null {
  const den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
  if (Math.abs(den) < 1e-12) return null
  const l0 = ((by - cy) * (x - cx) + (cx - bx) * (y - cy)) / den
  const l1 = ((cy - ay) * (x - cx) + (ax - cx) * (y - cy)) / den
  return [l0, l1, 1 - l0 - l1]
}

export function mapOnMesh(tris: Uint32Array, fx: Float64Array, fy: Float64Array, tx: Float64Array, ty: Float64Array, x: number, y: number): [number, number] | null {
  for (let k = 0; k < tris.length; k += 3) {
    const [a, b, c] = [tris[k]!, tris[k + 1]!, tris[k + 2]!]
    const l = barycentric(fx[a]!, fy[a]!, fx[b]!, fy[b]!, fx[c]!, fy[c]!, x, y)
    if (!l || l[0] < -1e-9 || l[1] < -1e-9 || l[2] < -1e-9) continue
    return [l[0] * tx[a]! + l[1] * tx[b]! + l[2] * tx[c]!, l[0] * ty[a]! + l[1] * ty[b]! + l[2] * ty[c]!]
  }
  return null
}

export function pinAngle(mesh: PuppetMesh, def: { x: Float64Array; y: Float64Array }, pin: Pin): number {
  if (pin.angle !== undefined) return pin.angle
  const r = mesh.spacing / 2
  let sum = 0
  let n = 0
  for (const [ox, oy] of [[r, 0], [0, r], [-r, 0], [0, -r]] as const) {
    const at = mapOnMesh(mesh.tris, mesh.vx, mesh.vy, def.x, def.y, pin.sx + ox, pin.sy + oy)
    if (!at) continue
    const d = Math.atan2(at[1] - pin.y, at[0] - pin.x) - Math.atan2(oy, ox)
    sum += Math.atan2(Math.sin(d), Math.cos(d))
    n++
  }
  return n ? sum / n : 0
}

const geodesics = new WeakMap<PuppetMesh, Map<string, Float64Array>>()

export function geodesic(mesh: PuppetMesh, x: number, y: number): Float64Array {
  let cache = geodesics.get(mesh)
  if (!cache) geodesics.set(mesh, (cache = new Map()))
  const key = `${x},${y}`
  const hit = cache.get(key)
  if (hit) return hit
  const n = mesh.vx.length
  const dist = new Float64Array(n).fill(Infinity)
  const heap: Array<[number, number]> = []
  const push = (d: number, v: number) => {
    heap.push([d, v])
    let i = heap.length - 1
    while (i > 0) {
      const p = (i - 1) >> 1
      if (heap[p]![0] <= heap[i]![0]) break
      ;[heap[p], heap[i]] = [heap[i]!, heap[p]!]
      i = p
    }
  }
  const pop = (): [number, number] => {
    const top = heap[0]!
    const last = heap.pop()!
    if (heap.length) {
      heap[0] = last
      let i = 0
      for (;;) {
        const l = 2 * i + 1
        const r = l + 1
        let m = i
        if (l < heap.length && heap[l]![0] < heap[m]![0]) m = l
        if (r < heap.length && heap[r]![0] < heap[m]![0]) m = r
        if (m === i) break
        ;[heap[m], heap[i]] = [heap[i]!, heap[m]!]
        i = m
      }
    }
    return top
  }
  const reach = mesh.spacing * 1.5
  for (let v = 0; v < n; v++) {
    const d = Math.hypot(mesh.vx[v]! - x, mesh.vy[v]! - y)
    if (d <= reach && d < dist[v]!) {
      dist[v] = d
      push(d, v)
    }
  }
  if (!heap.length) {
    let best = 0
    for (let v = 1; v < n; v++) if (Math.hypot(mesh.vx[v]! - x, mesh.vy[v]! - y) < Math.hypot(mesh.vx[best]! - x, mesh.vy[best]! - y)) best = v
    dist[best] = Math.hypot(mesh.vx[best]! - x, mesh.vy[best]! - y)
    push(dist[best]!, best)
  }
  while (heap.length) {
    const [d, v] = pop()
    if (d > dist[v]!) continue
    for (let k = mesh.start[v]!; k < mesh.start[v + 1]!; k++) {
      const u = mesh.adj[k]!
      const nd = d + Math.hypot(mesh.vx[u]! - mesh.vx[v]!, mesh.vy[u]! - mesh.vy[v]!)
      if (nd < dist[u]!) {
        dist[u] = nd
        push(nd, u)
      }
    }
  }
  cache.set(key, dist)
  return dist
}

export function deformMesh(mesh: PuppetMesh, pins: readonly Pin[], settings: PuppetSettings): { x: Float64Array; y: Float64Array } {
  const n = mesh.vx.length
  const x = Float64Array.from(mesh.vx)
  const y = Float64Array.from(mesh.vy)
  if (!pins.length) return { x, y }
  const radius = mesh.spacing
  const { handles, owner } = pinHandles(pins, radius)
  const geo = pins.map((p) => geodesic(mesh, p.sx, p.sy))
  const satellite = handles.map((_, k) => k > 0 && owner[k] === owner[k - 1])
  const w = new Float64Array(handles.length)
  for (let v = 0; v < n; v++) {
    for (let k = 0; k < handles.length; k++) {
      const d = geo[owner[k]!]![v]!
      const d2 = satellite[k] ? d * d + radius * radius : d * d
      w[k] = d2 < 1e-12 ? Infinity : 1 / d2
    }
    ;[x[v], y[v]] = mlsMap(settings.mode, handles, w, mesh.vx[v]!, mesh.vy[v]!)
  }
  return { x, y }
}

export function fieldNodes(width: number, height: number, maxNodes: number): { gw: number; gh: number } {
  const cell = Math.max(width, height) / (maxNodes - 1)
  return { gw: Math.max(2, Math.min(maxNodes, Math.ceil(width / cell) + 1)), gh: Math.max(2, Math.min(maxNodes, Math.ceil(height / cell) + 1)) }
}

export function meshField(mesh: PuppetMesh, def: { x: Float64Array; y: Float64Array }, width: number, height: number, maxNodes: number): PuppetField {
  const { gw, gh } = fieldNodes(width, height, maxNodes)
  const sx = (gw - 1) / width
  const sy = (gh - 1) / height
  const src = new Float64Array(gw * gh * 2)
  const covered = new Uint8Array(gw * gh)
  const t = mesh.tris
  for (let k = 0; k < t.length; k += 3) {
    const [a, b, c] = [t[k]!, t[k + 1]!, t[k + 2]!]
    const i0 = Math.max(0, Math.ceil(Math.min(def.x[a]!, def.x[b]!, def.x[c]!) * sx))
    const i1 = Math.min(gw - 1, Math.floor(Math.max(def.x[a]!, def.x[b]!, def.x[c]!) * sx))
    const j0 = Math.max(0, Math.ceil(Math.min(def.y[a]!, def.y[b]!, def.y[c]!) * sy))
    const j1 = Math.min(gh - 1, Math.floor(Math.max(def.y[a]!, def.y[b]!, def.y[c]!) * sy))
    for (let j = j0; j <= j1; j++) {
      for (let i = i0; i <= i1; i++) {
        const node = j * gw + i
        if (covered[node]) continue
        const l = barycentric(def.x[a]!, def.y[a]!, def.x[b]!, def.y[b]!, def.x[c]!, def.y[c]!, i / sx, j / sy)
        if (!l || l[0] < -1e-9 || l[1] < -1e-9 || l[2] < -1e-9) continue
        covered[node] = 1
        src[node * 2] = l[0] * mesh.vx[a]! + l[1] * mesh.vx[b]! + l[2] * mesh.vx[c]!
        src[node * 2 + 1] = l[0] * mesh.vy[a]! + l[1] * mesh.vy[b]! + l[2] * mesh.vy[c]!
      }
    }
  }
  const queue = new Int32Array(gw * gh)
  let head = 0
  let tail = 0
  for (let k = 0; k < covered.length; k++) if (covered[k]) queue[tail++] = k
  const d = new Float32Array(gw * gh * 2)
  if (tail === 0) return { gw, gh, d }
  const inside = Uint8Array.from(covered)
  while (head < tail) {
    const k = queue[head++]!
    const i = k % gw
    const j = (k - i) / gw
    for (const [ni, nj] of [[i - 1, j], [i + 1, j], [i, j - 1], [i, j + 1]] as const) {
      if (ni < 0 || nj < 0 || ni >= gw || nj >= gh) continue
      const m = nj * gw + ni
      if (covered[m]) continue
      covered[m] = 1
      const x = src[k * 2]! + (ni - i) / sx
      const y = src[k * 2 + 1]! + (nj - j) / sy
      const [cx, cy] = isClear(mesh.clear, x, y) || !isClear(mesh.clear, src[k * 2]!, src[k * 2 + 1]!) ? [x, y] : [src[k * 2]!, src[k * 2 + 1]!]
      src[m * 2] = cx
      src[m * 2 + 1] = cy
      queue[tail++] = m
    }
  }
  for (let k = 0; k < covered.length; k++) {
    if (inside[k]) continue
    const [x, y] = clearSource(mesh.clear, src[k * 2]!, src[k * 2 + 1]!)
    src[k * 2] = x
    src[k * 2 + 1] = y
  }
  for (let j = 0; j < gh; j++) {
    for (let i = 0; i < gw; i++) {
      const k = j * gw + i
      d[k * 2] = src[k * 2]! - i / sx
      d[k * 2 + 1] = src[k * 2 + 1]! - j / sy
    }
  }
  return { gw, gh, d }
}

import type { PathAnchor, PathInfo, Subpath } from './types.ts'

export const corner = (x: number, y: number): PathAnchor => [x, y, x, y, x, y]

export const smooth = (x: number, y: number, hx: number, hy: number): PathAnchor => [x, y, 2 * x - hx, 2 * y - hy, hx, hy]

export type CurvePoint = readonly [number, number, boolean]

export function curvatureAnchors(points: readonly CurvePoint[], closed: boolean): PathAnchor[] {
  const n = points.length
  return points.map(([x, y, sharp], i) => {
    const prev = closed || i > 0 ? points[(i + n - 1) % n]! : null
    const next = closed || i < n - 1 ? points[(i + 1) % n]! : null
    if (sharp || !prev || !next || n < 3) return corner(x, y)
    const tx = next[0] - prev[0]
    const ty = next[1] - prev[1]
    const len = Math.hypot(tx, ty)
    if (len === 0) return corner(x, y)
    const din = Math.hypot(x - prev[0], y - prev[1]) / 3
    const dout = Math.hypot(next[0] - x, next[1] - y) / 3
    const ux = tx / len
    const uy = ty / len
    return [x, y, x - ux * din, y - uy * din, x + ux * dout, y + uy * dout]
  })
}

const round = (v: number) => Math.round(v * 100) / 100

export function roundAnchor(a: PathAnchor): PathAnchor {
  return [round(a[0]), round(a[1]), round(a[2]), round(a[3]), round(a[4]), round(a[5])]
}

function cubic(out: number[], a: PathAnchor, b: PathAnchor): void {
  const [x0, y0] = a
  const x1 = a[4]
  const y1 = a[5]
  const x2 = b[2]
  const y2 = b[3]
  const [x3, y3] = b
  const straight = x1 === x0 && y1 === y0 && x2 === x3 && y2 === y3
  const len = Math.hypot(x1 - x0, y1 - y0) + Math.hypot(x2 - x1, y2 - y1) + Math.hypot(x3 - x2, y3 - y2)
  const n = straight ? 1 : Math.min(64, Math.max(1, Math.ceil(len / 4)))
  for (let i = 1; i <= n; i++) {
    const t = i / n
    const u = 1 - t
    out.push(u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3, u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3)
  }
}

export function flatten(subpaths: readonly Subpath[]): number[][] {
  return subpaths.map((sp) => {
    const a = sp.anchors
    const pts = [a[0]![0], a[0]![1]]
    for (let i = 1; i < a.length; i++) cubic(pts, a[i - 1]!, a[i]!)
    if (sp.closed && a.length > 1) cubic(pts, a[a.length - 1]!, a[0]!)
    return pts
  })
}

export function pathOf(paths: readonly PathInfo[] | undefined, id: string | null, activeLayer?: string): PathInfo | null {
  const path = (id && paths?.find((p) => p.id === id)) || null
  const owner = path ? pathOwner(path) : undefined
  return owner && owner !== activeLayer ? null : path
}

export function pathOwner(path: PathInfo): string | undefined {
  return path.vector_mask ?? path.type_path
}

export interface AnchorRef {
  readonly subpath: number
  readonly index: number
}

export function hitAnchor(subpaths: readonly Subpath[], x: number, y: number, tol: number): AnchorRef | null {
  let best: AnchorRef | null = null
  let bestD = tol
  subpaths.forEach((sp, s) =>
    sp.anchors.forEach((a, i) => {
      const d = Math.hypot(a[0] - x, a[1] - y)
      if (d <= bestD) {
        bestD = d
        best = { subpath: s, index: i }
      }
    }),
  )
  return best
}

export function hitHandle(subpaths: readonly Subpath[], ref: AnchorRef | null, x: number, y: number, tol: number): 'in' | 'out' | null {
  const a = ref ? subpaths[ref.subpath]?.anchors[ref.index] : undefined
  if (!a) return null
  const near = (hx: number, hy: number) => (hx !== a[0] || hy !== a[1]) && Math.hypot(hx - x, hy - y) <= tol
  if (near(a[4], a[5])) return 'out'
  if (near(a[2], a[3])) return 'in'
  return null
}

function inside(line: readonly number[], x: number, y: number): boolean {
  let hit = false
  for (let i = 0, j = line.length - 2; i < line.length; j = i, i += 2) {
    const xi = line[i]!
    const yi = line[i + 1]!
    const xj = line[j]!
    const yj = line[j + 1]!
    if (yi > y !== yj > y && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) hit = !hit
  }
  return hit
}

function nearLine(line: readonly number[], x: number, y: number, tol: number): boolean {
  for (let i = 0; i + 3 < line.length; i += 2) {
    const ax = line[i]!
    const ay = line[i + 1]!
    const dx = line[i + 2]! - ax
    const dy = line[i + 3]! - ay
    const t = Math.max(0, Math.min(1, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy || 1)))
    if (Math.hypot(ax + t * dx - x, ay + t * dy - y) <= tol) return true
  }
  return false
}

export function hitSubpath(subpaths: readonly Subpath[], x: number, y: number, tol: number): number | null {
  const lines = flatten(subpaths)
  for (let s = lines.length - 1; s >= 0; s--) {
    if (nearLine(lines[s]!, x, y, tol) || (subpaths[s]!.closed && inside(lines[s]!, x, y))) return s
  }
  return null
}

const shift = (a: PathAnchor, dx: number, dy: number): PathAnchor => [a[0] + dx, a[1] + dy, a[2] + dx, a[3] + dy, a[4] + dx, a[5] + dy]

function replace(subpaths: readonly Subpath[], s: number, anchors: PathAnchor[]): Subpath[] {
  return subpaths.map((sp, k) => (k === s ? { closed: sp.closed, anchors: anchors.map(roundAnchor) } : sp))
}

export function moveSubpath(subpaths: readonly Subpath[], s: number, dx: number, dy: number): Subpath[] {
  return replace(subpaths, s, subpaths[s]!.anchors.map((a) => shift(a, dx, dy)))
}

export function moveAnchor(subpaths: readonly Subpath[], ref: AnchorRef, dx: number, dy: number): Subpath[] {
  return replace(subpaths, ref.subpath, subpaths[ref.subpath]!.anchors.map((a, i) => (i === ref.index ? shift(a, dx, dy) : a)))
}

export function moveHandle(subpaths: readonly Subpath[], ref: AnchorRef, which: 'in' | 'out', x: number, y: number, independent: boolean): Subpath[] {
  return replace(
    subpaths,
    ref.subpath,
    subpaths[ref.subpath]!.anchors.map((a, i) => {
      if (i !== ref.index) return a
      const [ax, ay] = a
      const other = which === 'out' ? [a[2], a[3]] : [a[4], a[5]]
      let [ox, oy] = other as [number, number]
      const len = Math.hypot(ox - ax, oy - ay)
      const d = Math.hypot(x - ax, y - ay)
      if (!independent && len > 0 && d > 0) {
        ox = ax - ((x - ax) / d) * len
        oy = ay - ((y - ay) / d) * len
      }
      return which === 'out' ? [ax, ay, ox, oy, x, y] : [ax, ay, x, y, ox, oy]
    }),
  )
}

export function deleteAnchor(subpaths: readonly Subpath[], ref: AnchorRef): Subpath[] {
  const anchors = subpaths[ref.subpath]!.anchors.filter((_, i) => i !== ref.index)
  if (anchors.length === 0) return subpaths.filter((_, k) => k !== ref.subpath)
  return subpaths.map((sp, k) => (k === ref.subpath ? { closed: sp.closed && anchors.length > 2, anchors } : sp))
}

export function hitSegment(subpaths: readonly Subpath[], x: number, y: number, tol: number): { subpath: number; index: number; t: number } | null {
  let best: { subpath: number; index: number; t: number } | null = null
  let bestD = tol
  subpaths.forEach((sp, s) => {
    const a = sp.anchors
    const count = sp.closed ? a.length : a.length - 1
    for (let i = 0; i < count; i++) {
      const p = a[i]!
      const q = a[(i + 1) % a.length]!
      const at = (t: number) => {
        const u = 1 - t
        return [
          u * u * u * p[0] + 3 * u * u * t * p[4] + 3 * u * t * t * q[2] + t * t * t * q[0],
          u * u * u * p[1] + 3 * u * u * t * p[5] + 3 * u * t * t * q[3] + t * t * t * q[1],
        ] as const
      }
      const dist = (t: number) => {
        const [px, py] = at(t)
        return Math.hypot(px - x, py - y)
      }
      let bt = 0
      let bd = Infinity
      for (let k = 0; k <= 64; k++) {
        const d = dist(k / 64)
        if (d < bd) {
          bd = d
          bt = k / 64
        }
      }
      for (let step = 1 / 128; step > 1e-5; step /= 2) {
        for (const t of [bt - step, bt + step]) {
          if (t > 0 && t < 1 && dist(t) < bd) {
            bd = dist(t)
            bt = t
          }
        }
      }
      if (bd <= bestD && bt > 0.001 && bt < 0.999) {
        bestD = bd
        best = { subpath: s, index: i, t: bt }
      }
    }
  })
  return best
}

export function insertAnchor(subpaths: readonly Subpath[], seg: { subpath: number; index: number; t: number }): Subpath[] {
  const sp = subpaths[seg.subpath]!
  const a = sp.anchors
  const j = (seg.index + 1) % a.length
  const p = a[seg.index]!
  const q = a[j]!
  const t = seg.t
  const lerp = (u: number, v: number) => u + (v - u) * t
  const p01 = [lerp(p[0], p[4]), lerp(p[1], p[5])]
  const p12 = [lerp(p[4], q[2]), lerp(p[5], q[3])]
  const p23 = [lerp(q[2], q[0]), lerp(q[3], q[1])]
  const p012 = [lerp(p01[0]!, p12[0]!), lerp(p01[1]!, p12[1]!)]
  const p123 = [lerp(p12[0]!, p23[0]!), lerp(p12[1]!, p23[1]!)]
  const m = [lerp(p012[0]!, p123[0]!), lerp(p012[1]!, p123[1]!)]
  const next = a.map((x) => [...x] as unknown as PathAnchor)
  next[seg.index] = [p[0], p[1], p[2], p[3], p01[0]!, p01[1]!]
  next[j] = [q[0], q[1], p23[0]!, p23[1]!, q[4], q[5]]
  next.splice(seg.index + 1, 0, [m[0]!, m[1]!, p012[0]!, p012[1]!, p123[0]!, p123[1]!])
  return replace(subpaths, seg.subpath, next)
}

export function convertAnchor(subpaths: readonly Subpath[], ref: AnchorRef, handle: { x: number; y: number } | null): Subpath[] {
  return replace(
    subpaths,
    ref.subpath,
    subpaths[ref.subpath]!.anchors.map((a, i) => (i !== ref.index ? a : handle ? smooth(a[0], a[1], handle.x, handle.y) : corner(a[0], a[1]))),
  )
}

function simplify(points: readonly number[], tolerance: number): number[] {
  const n = points.length / 2
  if (n <= 2) return [...points]
  const keep = new Uint8Array(n)
  keep[0] = 1
  keep[n - 1] = 1
  const stack: Array<[number, number]> = [[0, n - 1]]
  while (stack.length) {
    const [a, b] = stack.pop()!
    const ax = points[a * 2]!
    const ay = points[a * 2 + 1]!
    const dx = points[b * 2]! - ax
    const dy = points[b * 2 + 1]! - ay
    const len = Math.hypot(dx, dy) || 1
    let worst = -1
    let at = -1
    for (let i = a + 1; i < b; i++) {
      const d = Math.abs((points[i * 2]! - ax) * dy - (points[i * 2 + 1]! - ay) * dx) / len
      if (d > worst) {
        worst = d
        at = i
      }
    }
    if (worst > tolerance && at > 0) {
      keep[at] = 1
      stack.push([a, at], [at, b])
    }
  }
  const out: number[] = []
  for (let i = 0; i < n; i++) if (keep[i]) out.push(points[i * 2]!, points[i * 2 + 1]!)
  return out
}

export function fitFreeform(points: readonly number[], tolerance: number, closed: boolean): PathAnchor[] {
  const pts = simplify(points, tolerance)
  const n = pts.length / 2
  const at = (i: number): [number, number] => {
    const k = closed ? ((i % n) + n) % n : Math.min(n - 1, Math.max(0, i))
    return [pts[k * 2]!, pts[k * 2 + 1]!]
  }
  const anchors: PathAnchor[] = []
  for (let i = 0; i < n; i++) {
    const [x, y] = at(i)
    if (!closed && (i === 0 || i === n - 1)) {
      anchors.push(roundAnchor([x, y, x, y, x, y]))
      continue
    }
    const [px, py] = at(i - 1)
    const [nx, ny] = at(i + 1)
    const tx = (nx - px) / 6
    const ty = (ny - py) / 6
    anchors.push(roundAnchor([x, y, x - tx, y - ty, x + tx, y + ty]))
  }
  return anchors
}

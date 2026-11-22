import type { PathAnchor, PathInfo, Subpath } from './types.ts'

// Vector paths on the page (protocol §5.16): the Pen tool's edits and the same
// flattening the worker uses, for Stroke Path and the overlay.

export const corner = (x: number, y: number): PathAnchor => [x, y, x, y, x, y]

// A smooth anchor at (x, y) whose outgoing handle is at (hx, hy).
export const smooth = (x: number, y: number, hx: number, hy: number): PathAnchor => [x, y, 2 * x - hx, 2 * y - hy, hx, hy]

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

// One polyline per subpath; closed ones end back at their first point.
export function flatten(subpaths: readonly Subpath[]): number[][] {
  return subpaths.map((sp) => {
    const a = sp.anchors
    const pts = [a[0]![0], a[0]![1]]
    for (let i = 1; i < a.length; i++) cubic(pts, a[i - 1]!, a[i]!)
    if (sp.closed && a.length > 1) cubic(pts, a[a.length - 1]!, a[0]!)
    return pts
  })
}

export function pathOf(paths: readonly PathInfo[] | undefined, id: string | null): PathInfo | null {
  return (id && paths?.find((p) => p.id === id)) || null
}

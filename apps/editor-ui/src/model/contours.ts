import type { ContourPointWire, ContourWire } from './types.ts'

export const LINEAR_CONTOUR: ContourWire = { name: 'Linear', points: [[0, 0], [255, 255]] }

export const CONTOUR_PRESETS: readonly ContourWire[] = [
  LINEAR_CONTOUR,
  { name: 'Cone', points: [[0, 0, true], [127.5, 255, true], [255, 0, true]] },
  { name: 'Cone - Inverted', points: [[0, 255, true], [127.5, 0, true], [255, 255, true]] },
  { name: 'Gaussian', points: [[0, 0], [64, 22], [128, 128], [192, 233], [255, 255]] },
  { name: 'Half Round', points: [[0, 0], [36, 130], [89, 194], [155, 235], [255, 255]] },
  { name: 'Ring', points: [[0, 0], [64, 50], [128, 255], [192, 50], [255, 0]] },
  { name: 'Ring - Double', points: [[0, 0], [48, 230], [96, 30], [160, 30], [208, 230], [255, 0]] },
  { name: 'Rolling Slope - Descending', points: [[0, 255], [64, 170], [128, 190], [192, 60], [255, 0]] },
  { name: 'Rounded Steps', points: [[0, 0], [40, 10], [64, 85], [96, 90], [128, 170], [160, 175], [192, 250], [255, 255]] },
  {
    name: 'Sawtooth 1',
    points: [[0, 0, true], [63, 255, true], [64, 0, true], [127, 255, true], [128, 0, true], [191, 255, true], [192, 0, true], [255, 255, true]],
  },
]

const corner = (p: ContourPointWire): boolean => p.length === 3 && p[2]

export function contourAt(c: ContourWire, x: number): number {
  const p = c.points
  const n = p.length
  if (n === 0) return x
  const first = p[0]!
  const last = p[n - 1]!
  if (n === 1 || x <= first[0]) return Math.min(255, Math.max(0, first[1]))
  if (x >= last[0]) return Math.min(255, Math.max(0, last[1]))
  let k = 0
  while (k + 2 < n && x > p[k + 1]![0]) k++
  const a = p[k]!
  const b = p[k + 1]!
  const h = b[0] - a[0]
  if (h <= 0) return Math.min(255, Math.max(0, b[1]))
  const secant = (b[1] - a[1]) / h
  const slope = (i: number, j: number) => (p[j]![1] - p[i]![1]) / Math.max(p[j]![0] - p[i]![0], 1e-9)
  const tangent = (i: number, outgoing: boolean) => {
    if (corner(p[i]!) || i === 0 || i === n - 1) return outgoing ? (i + 1 < n ? slope(i, i + 1) : secant) : i > 0 ? slope(i - 1, i) : secant
    return slope(i - 1, i + 1)
  }
  const m0 = tangent(k, true) * h
  const m1 = tangent(k + 1, false) * h
  const t = (x - a[0]) / h
  const t2 = t * t
  const t3 = t2 * t
  const y = (2 * t3 - 3 * t2 + 1) * a[1] + (t3 - 2 * t2 + t) * m0 + (-2 * t3 + 3 * t2) * b[1] + (t3 - t2) * m1
  return Math.min(255, Math.max(0, y))
}

export function contourPath(c: ContourWire, size: number, steps = 64): string {
  const pts: string[] = []
  for (let i = 0; i <= steps; i++) {
    const x = (i / steps) * 255
    const y = contourAt(c, x)
    pts.push(`${((x / 255) * size).toFixed(2)},${(size - (y / 255) * size).toFixed(2)}`)
  }
  return `M${pts.join(' L')}`
}

export const sameContour = (a: ContourWire | undefined, b: ContourWire | undefined): boolean =>
  JSON.stringify((a ?? LINEAR_CONTOUR).points) === JSON.stringify((b ?? LINEAR_CONTOUR).points)

export function withPoint(c: ContourWire, x: number, y: number): ContourWire {
  const px = Math.min(255, Math.max(0, Math.round(x)))
  const py = Math.min(255, Math.max(0, Math.round(y)))
  if (c.points.some((p) => p[0] === px)) return c
  const points = [...c.points, [px, py] as const].sort((a, b) => a[0] - b[0])
  return { name: 'Custom', points: points.slice(0, 32) }
}

export function movePoint(c: ContourWire, index: number, x: number, y: number): ContourWire {
  const prev = c.points[index - 1]
  const next = c.points[index + 1]
  const lo = prev ? prev[0] + 1 : 0
  const hi = next ? next[0] - 1 : 255
  const first = index === 0
  const last = index === c.points.length - 1
  const px = first ? 0 : last ? 255 : Math.min(hi, Math.max(lo, Math.round(x)))
  const py = Math.min(255, Math.max(0, Math.round(y)))
  const old = c.points[index]!
  const point: ContourPointWire = corner(old) ? [px, py, true] : [px, py]
  return { name: 'Custom', points: c.points.map((p, i) => (i === index ? point : p)) }
}

export function removePoint(c: ContourWire, index: number): ContourWire {
  if (index === 0 || index === c.points.length - 1 || c.points.length <= 2) return c
  return { name: 'Custom', points: c.points.filter((_, i) => i !== index) }
}

export function toggleCorner(c: ContourWire, index: number): ContourWire {
  return { name: 'Custom', points: c.points.map((p, i) => (i === index ? (corner(p) ? [p[0], p[1]] : [p[0], p[1], true]) : p)) }
}

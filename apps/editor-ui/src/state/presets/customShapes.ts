import type { PathAnchor, Subpath } from '../../model/types.ts'
import { persisted } from '../../platform/storage.ts'

export interface CustomShape {
  readonly id: string
  readonly name: string
  readonly aspect: number
  readonly subpaths: readonly Subpath[]
  readonly user?: boolean
}

const KEY = 'dopame.customShapes'
const K = 0.5523

const corner = (x: number, y: number): PathAnchor => [x, y, x, y, x, y]

const polygon = (pts: ReadonlyArray<readonly [number, number]>, op?: Subpath['op']): Subpath => ({
  closed: true,
  anchors: pts.map(([x, y]) => corner(x, y)),
  ...(op ? { op } : {}),
})

const circle = (cx: number, cy: number, r: number, op?: Subpath['op']): Subpath => ({
  closed: true,
  anchors: [
    [cx, cy - r, cx - r * K, cy - r, cx + r * K, cy - r],
    [cx + r, cy, cx + r, cy - r * K, cx + r, cy + r * K],
    [cx, cy + r, cx + r * K, cy + r, cx - r * K, cy + r],
    [cx - r, cy, cx - r, cy + r * K, cx - r, cy - r * K],
  ],
  ...(op ? { op } : {}),
})

function star(points: number, inner: number): Subpath {
  const pts: Array<[number, number]> = []
  for (let i = 0; i < points * 2; i++) {
    const a = -Math.PI / 2 + (Math.PI * i) / points
    const r = i % 2 === 0 ? 0.5 : 0.5 * inner
    pts.push([0.5 + Math.cos(a) * r, 0.5 + Math.sin(a) * r])
  }
  return polygon(pts)
}

function heart(): Subpath {
  const pts: Array<[number, number]> = []
  for (let i = 0; i < 48; i++) {
    const t = (2 * Math.PI * i) / 48
    const x = 16 * Math.sin(t) ** 3
    const y = 13 * Math.cos(t) - 5 * Math.cos(2 * t) - 2 * Math.cos(3 * t) - Math.cos(4 * t)
    pts.push([0.5 + x / 34, 0.47 - y / 34])
  }
  return polygon(pts)
}

export const BUILTIN_SHAPES: readonly CustomShape[] = [
  { id: 'arrow', name: 'Arrow', aspect: 1.6, subpaths: [polygon([[0, 0.3], [0.6, 0.3], [0.6, 0], [1, 0.5], [0.6, 1], [0.6, 0.7], [0, 0.7]])] },
  { id: 'star', name: 'Star', aspect: 1, subpaths: [star(5, 0.42)] },
  { id: 'heart', name: 'Heart', aspect: 1.06, subpaths: [heart()] },
  { id: 'check', name: 'Check', aspect: 1.25, subpaths: [polygon([[0, 0.55], [0.15, 0.4], [0.38, 0.62], [0.85, 0.08], [1, 0.22], [0.38, 0.92]])] },
  { id: 'cross', name: 'Cross', aspect: 1, subpaths: [polygon([[0.15, 0], [0.5, 0.35], [0.85, 0], [1, 0.15], [0.65, 0.5], [1, 0.85], [0.85, 1], [0.5, 0.65], [0.15, 1], [0, 0.85], [0.35, 0.5], [0, 0.15]])] },
  { id: 'plus', name: 'Plus', aspect: 1, subpaths: [polygon([[0.35, 0], [0.65, 0], [0.65, 0.35], [1, 0.35], [1, 0.65], [0.65, 0.65], [0.65, 1], [0.35, 1], [0.35, 0.65], [0, 0.65], [0, 0.35], [0.35, 0.35]])] },
  { id: 'lightning', name: 'Lightning', aspect: 0.6, subpaths: [polygon([[0.55, 0], [0.05, 0.58], [0.45, 0.58], [0.3, 1], [0.95, 0.38], [0.55, 0.38], [0.75, 0]])] },
  { id: 'bubble', name: 'Speech Bubble', aspect: 1.3, subpaths: [polygon([[0, 0], [1, 0], [1, 0.72], [0.45, 0.72], [0.18, 1], [0.24, 0.72], [0, 0.72]])] },
  { id: 'ring', name: 'Ring', aspect: 1, subpaths: [circle(0.5, 0.5, 0.5), circle(0.5, 0.5, 0.32, 'subtract')] },
  { id: 'frame', name: 'Frame', aspect: 1, subpaths: [polygon([[0, 0], [1, 0], [1, 1], [0, 1]]), polygon([[0.15, 0.15], [0.85, 0.15], [0.85, 0.85], [0.15, 0.85]], 'subtract')] },
  { id: 'moon', name: 'Crescent', aspect: 1, subpaths: [circle(0.5, 0.5, 0.5), circle(0.72, 0.38, 0.42, 'subtract')] },
  { id: 'triangle', name: 'Triangle', aspect: 1.15, subpaths: [polygon([[0.5, 0], [1, 1], [0, 1]])] },
]

function isSubpaths(v: unknown): v is Subpath[] {
  return Array.isArray(v) && v.every((s) => typeof s === 'object' && s !== null && Array.isArray((s as Subpath).anchors))
}

const userShapes = persisted<CustomShape[], readonly CustomShape[]>(
  KEY,
  (v) => {
    if (!Array.isArray(v)) return []
    return v.filter((s): s is CustomShape => typeof s?.id === 'string' && typeof s?.name === 'string' && typeof s?.aspect === 'number' && isSubpaths(s?.subpaths)).map((s) => ({ ...s, user: true }))
  },
  () => [],
  (shapes) => shapes.map(({ user: _user, ...s }) => s),
)

export function loadUserShapes(): CustomShape[] {
  return userShapes.load()
}

export function saveUserShapes(shapes: readonly CustomShape[]): void {
  userShapes.save(shapes)
}

export function allShapes(user: readonly CustomShape[]): readonly CustomShape[] {
  return [...BUILTIN_SHAPES, ...user]
}

export function fitShape(shape: CustomShape, box: { x: number; y: number; w: number; h: number }): Subpath[] {
  const map = (a: PathAnchor): PathAnchor => [
    box.x + a[0] * box.w,
    box.y + a[1] * box.h,
    box.x + a[2] * box.w,
    box.y + a[3] * box.h,
    box.x + a[4] * box.w,
    box.y + a[5] * box.h,
  ]
  return shape.subpaths.map((s) => ({ ...s, anchors: s.anchors.map(map) }))
}

export function shapeFromSubpaths(id: string, name: string, subpaths: readonly Subpath[]): CustomShape | null {
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (const s of subpaths) {
    for (const a of s.anchors) {
      for (let k = 0; k < 6; k += 2) {
        x0 = Math.min(x0, a[k]!)
        x1 = Math.max(x1, a[k]!)
        y0 = Math.min(y0, a[k + 1]!)
        y1 = Math.max(y1, a[k + 1]!)
      }
    }
  }
  const w = x1 - x0
  const h = y1 - y0
  if (!(w > 0) || !(h > 0)) return null
  const norm = (a: PathAnchor): PathAnchor => [(a[0] - x0) / w, (a[1] - y0) / h, (a[2] - x0) / w, (a[3] - y0) / h, (a[4] - x0) / w, (a[5] - y0) / h]
  return { id, name, aspect: w / h, subpaths: subpaths.map((s) => ({ ...s, anchors: s.anchors.map(norm) })), user: true }
}

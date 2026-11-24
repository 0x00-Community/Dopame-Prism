export interface ViewGeometry {
  readonly zoom: number
  readonly panX: number
  readonly panY: number
  readonly rotation?: number
}

export type Matrix2d = readonly [number, number, number, number, number, number]

const radians = (view: ViewGeometry): number => ((view.rotation ?? 0) * Math.PI) / 180

export const isRotated = (view: ViewGeometry): boolean => (view.rotation ?? 0) % 360 !== 0

export function viewRotationMatrix(view: ViewGeometry, width: number, height: number): Matrix2d {
  const a = radians(view)
  const c = Math.cos(a)
  const s = Math.sin(a)
  const cx = width / 2
  const cy = height / 2
  return [c, s, -s, c, cx - c * cx + s * cy, cy - s * cx - c * cy]
}

export function rotateScreen(view: ViewGeometry, width: number, height: number, x: number, y: number): [number, number] {
  if (!isRotated(view)) return [x, y]
  const [a, b, c, d, e, f] = viewRotationMatrix(view, width, height)
  return [a * x + c * y + e, b * x + d * y + f]
}

export function unrotateScreen(view: ViewGeometry, width: number, height: number, x: number, y: number): [number, number] {
  if (!isRotated(view)) return [x, y]
  const r = radians(view)
  const c = Math.cos(r)
  const s = Math.sin(r)
  const ox = x - width / 2
  const oy = y - height / 2
  return [width / 2 + c * ox + s * oy, height / 2 - s * ox + c * oy]
}

export function screenToDoc(view: ViewGeometry, dpr: number, width: number, height: number, x: number, y: number): [number, number] {
  const [ux, uy] = unrotateScreen(view, width, height, x, y)
  const s = view.zoom * dpr
  return [(ux - view.panX) / s, (uy - view.panY) / s]
}

export function docToScreen(view: ViewGeometry, dpr: number, width: number, height: number, x: number, y: number): [number, number] {
  const s = view.zoom * dpr
  return rotateScreen(view, width, height, x * s + view.panX, y * s + view.panY)
}

export function visibleDocRect(view: ViewGeometry, dpr: number, width: number, height: number): { x0: number; y0: number; x1: number; y1: number } {
  const corners = [
    screenToDoc(view, dpr, width, height, 0, 0),
    screenToDoc(view, dpr, width, height, width, 0),
    screenToDoc(view, dpr, width, height, 0, height),
    screenToDoc(view, dpr, width, height, width, height),
  ]
  return {
    x0: Math.min(...corners.map((c) => c[0])),
    y0: Math.min(...corners.map((c) => c[1])),
    x1: Math.max(...corners.map((c) => c[0])),
    y1: Math.max(...corners.map((c) => c[1])),
  }
}

export function applyViewRotation(ctx: CanvasRenderingContext2D, view: ViewGeometry, width: number, height: number): void {
  if (!isRotated(view)) return
  const [a, b, c, d, e, f] = viewRotationMatrix(view, width, height)
  ctx.setTransform(a, b, c, d, e, f)
}

export function rotateDelta(view: ViewGeometry, dx: number, dy: number): [number, number] {
  if (!isRotated(view)) return [dx, dy]
  const r = radians(view)
  const c = Math.cos(r)
  const s = Math.sin(r)
  return [c * dx + s * dy, -s * dx + c * dy]
}

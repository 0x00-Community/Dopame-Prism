export interface ViewGeometry {
  readonly zoom: number
  readonly panX: number
  readonly panY: number
  readonly rotation?: number
  readonly flip?: boolean
}

export type Matrix2d = readonly [number, number, number, number, number, number]

const radians = (view: ViewGeometry): number => ((view.rotation ?? 0) * Math.PI) / 180

export const isRotated = (view: ViewGeometry): boolean => (view.rotation ?? 0) % 360 !== 0

export const isTransformed = (view: ViewGeometry): boolean => isRotated(view) || !!view.flip

export function viewRotationMatrix(view: ViewGeometry, width: number, height: number): Matrix2d {
  const a = radians(view)
  const c = Math.cos(a)
  const s = Math.sin(a)
  const f = view.flip ? -1 : 1
  const cx = Math.round(width) / 2
  const cy = Math.round(height) / 2
  return [f * c, f * s, -s, c, cx - f * c * cx + s * cy, cy - f * s * cx - c * cy]
}

export function rotateScreen(view: ViewGeometry, width: number, height: number, x: number, y: number): [number, number] {
  if (!isTransformed(view)) return [x, y]
  const [a, b, c, d, e, f] = viewRotationMatrix(view, width, height)
  return [a * x + c * y + e, b * x + d * y + f]
}

export function unrotateScreen(view: ViewGeometry, width: number, height: number, x: number, y: number): [number, number] {
  if (!isTransformed(view)) return [x, y]
  const cx = Math.round(width) / 2
  const cy = Math.round(height) / 2
  const [dx, dy] = rotateDelta(view, x - cx, y - cy)
  return [cx + dx, cy + dy]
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
  if (!isTransformed(view)) return
  const [a, b, c, d, e, f] = viewRotationMatrix(view, width, height)
  ctx.setTransform(a, b, c, d, e, f)
}

export function rotateDelta(view: ViewGeometry, dx: number, dy: number): [number, number] {
  if (!isTransformed(view)) return [dx, dy]
  const r = radians(view)
  const c = Math.cos(r)
  const s = Math.sin(r)
  const x = c * dx + s * dy
  return [view.flip ? -x : x, -s * dx + c * dy]
}

export function viewAngle(view: ViewGeometry, degrees: number): number {
  return (view.flip ? -degrees : degrees) - (view.rotation ?? 0)
}

export function alignPan(view: ViewGeometry, panX: number, panY: number): [number, number] {
  if (isRotated(view)) return [panX, panY]
  return [Math.round(panX), Math.round(panY)]
}

export function sharpWeight(f: number, magnification: number): number {
  return Math.min(1, Math.max(0, (f - 0.5) * magnification + 0.5))
}

export function isWholeMagnification(magnification: number): boolean {
  return magnification >= 1 && Math.abs(magnification - Math.round(magnification)) < 1e-4
}

export function sharpSampling(view: ViewGeometry, dpr: number): boolean {
  const m = view.zoom * dpr
  return m >= 1 && (isRotated(view) || !isWholeMagnification(m))
}

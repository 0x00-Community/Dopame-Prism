import { applyViewRotation, type ViewGeometry } from '../../model/viewXf.ts'

export interface OverlaySurface {
  width: number
  height: number
  getContext(id: '2d'): CanvasRenderingContext2D | null
}

export interface OverlaySize {
  readonly width: number
  readonly height: number
}

export interface OverlayFrame {
  readonly ctx: CanvasRenderingContext2D
  readonly dpr: number
  readonly w: number
  readonly h: number
}

export function beginOverlay(canvas: OverlaySurface, size: OverlaySize, dpr: number, view?: ViewGeometry | null): OverlayFrame | null {
  const w = Math.round(size.width * dpr)
  const h = Math.round(size.height * dpr)
  if (canvas.width !== w) canvas.width = w
  if (canvas.height !== h) canvas.height = h
  const ctx = canvas.getContext('2d')
  if (!ctx) return null
  ctx.setTransform(1, 0, 0, 1, 0, 0)
  ctx.clearRect(0, 0, w, h)
  if (view) applyViewRotation(ctx, view, w, h)
  return { ctx, dpr, w, h }
}

export type DocToOverlay = (x: number, y: number) => [number, number]

export function docToOverlay(view: { readonly zoom: number; readonly panX: number; readonly panY: number }, dpr: number): DocToOverlay {
  return (x, y) => [x * view.zoom * dpr + view.panX, y * view.zoom * dpr + view.panY]
}

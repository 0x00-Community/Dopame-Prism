import type { Adjustment, FilterPreview, Rect, StrokeStyle } from './types.ts'

export type PageKind = 'pixels' | 'mask'

export type PageLoader = (layerId: string, kind: PageKind, level: number, rect: Rect) => Promise<Uint8Array | null>

export type CompositeLoader = (rect: Rect, level: number) => Promise<Uint8Array | null>

export interface LayerDisplayMeta {
  readonly id: string
  readonly visible: boolean
  readonly opacity: number
  readonly mode: number
  readonly mask: 0 | 1 | 2
  readonly maskValue: number
  // 'quickmask': the Quick Mask channel shown as Photoshop's red overlay (mask pages only)
  readonly op?: 'layer' | 'begin' | 'end' | 'adjust' | 'quickmask'
  readonly isolated?: boolean
  // a clipped layer's entry: blended source-atop (keeps the clipping group's alpha)
  readonly atop?: boolean
  readonly adjust?: Adjustment
  // Color Overlay, applied to the layer's pixels in the shader (protocol §5.12)
  readonly overlay?: { readonly color: readonly [number, number, number]; readonly opacity: number; readonly mode: number }
  // Gradient Overlay (applied before `overlay`): see gradientMeta in layerTree.ts.
  readonly gradient?: {
    readonly from: readonly [number, number, number]
    readonly to: readonly [number, number, number]
    readonly opacity: number
    readonly mode: number
    readonly radial: boolean
    readonly reverse: boolean
    readonly line: readonly [number, number, number]
  }
}

export interface FloatMove {
  readonly dx: number
  readonly dy: number
  readonly fill: readonly [number, number, number, number] | null
  // Free Transform of the selection: the inverse matrix [a, b, c, d, e, f] (dx, dy unused).
  readonly inverse?: readonly number[]
}

export interface ViewState {
  readonly zoom: number
  readonly panX: number
  readonly panY: number
  readonly dpr: number
  readonly selectionOffset: readonly [number, number]
  readonly hideSelection?: boolean
  // Select > Transform Selection: the ants drawn through this inverse matrix.
  readonly selectionInverse?: readonly number[] | null
  readonly cursor: { x: number; y: number; radius: number; angle?: number; roundness?: number } | null
  readonly line: { x0: number; y0: number; x1: number; y1: number } | null
  readonly time: number
}

export interface DisplayBackend {
  readonly kind: 'gpu' | 'cpu'
  readonly width: number
  readonly height: number
  readonly stroking: boolean
  readonly displayLevel: number
  readonly memoryBytes: number

  setLoader(loader: PageLoader, onLoaded: () => void): void
  setLayers(order: readonly LayerDisplayMeta[], activeId: string | null): void
  setSelection(rect: Rect | null, bytes?: Uint8Array): void
  invalidate(id: string, rect: Rect, bounds: Rect | null, kind?: PageKind): void
  warm(ids: readonly string[]): Promise<void>
  settle(): Promise<number>
  residentRects(id: string, rect: Rect, kind?: PageKind): Array<{ level: number; rect: Rect }>
  uploadAt(id: string, kind: PageKind, level: number, rect: Rect, bytes: Uint8Array): void
  uploadMask(id: string, rect: Rect, bytes: Uint8Array, value: number): void
  release(id: string): void
  unpin(id: string): void
  readPixels(source: 'composite' | { layer: string }, rect: Rect): Promise<Uint8Array>
  readMask(id: string, rect: Rect): Promise<Uint8Array>
  readFilterPreview(): Promise<{ rect: Rect; rgba: Uint8Array } | null>

  setTransform(id: string, inverse: readonly number[] | null, smooth?: boolean): void
  setHidden(id: string | null): void
  setOffset(id: string, dx: number, dy: number): void
  setFloat(move: FloatMove | null): void
  setAdjust(id: string | null, adj: Adjustment | null): void
  setFilter(id: string | null, params: FilterPreview | null): void
  bakeAdjust(id: string, rect: Rect, adj: Adjustment): void

  beginStroke(style: StrokeStyle): void
  addDabs(dabs: readonly number[]): void
  endStroke(): Promise<Rect | null>

  attach(canvas: HTMLCanvasElement): void
  frame(view: ViewState): void
  destroy(): void
}

export type DisplayFactory = (width: number, height: number, composite: CompositeLoader) => DisplayBackend

export function displayLevel(zoom: number, dpr: number, maxLevel = 4): number {
  return Math.max(0, Math.min(maxLevel, Math.floor(Math.log2(1 / (zoom * dpr)) + 1e-9)))
}

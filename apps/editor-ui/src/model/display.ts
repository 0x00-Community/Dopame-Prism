import type { ColorProfileInfo, DisplaySpace, ProofSetup } from './colorProfile.ts'
import type { ProofLut } from './proofLut.ts'
import type { Adjustment, FilterPreview, Rect, StrokeStyle } from './types.ts'
import type { PageData } from './tileReply.ts'

export interface Checker {
  readonly cell: number
  readonly light: number
  readonly dark: number
}

export type PageKind = 'pixels' | 'mask'

export type PageLoader = (layerId: string, kind: PageKind, level: number, rect: Rect) => Promise<PageData | null>

export type CompositeLoader = (rect: Rect, level: number, raw?: boolean) => Promise<Uint8Array | null>

export interface LayerDisplayMeta {
  readonly id: string
  readonly visible: boolean
  readonly opacity: number
  readonly fill?: number
  readonly blendIf?: readonly number[]
  readonly mode: number
  readonly mask: 0 | 1 | 2 | 3
  readonly maskValue: number
  readonly op?: 'layer' | 'begin' | 'end' | 'adjust' | 'quickmask' | 'mark'
  readonly isolated?: boolean
  readonly atop?: boolean
  readonly keepAlpha?: boolean
  readonly uncomposite?: boolean
  /** An end that knocks out to mark slot `mark` (or to transparency when `mark` is -1); see native.md §6.117. */
  readonly knockout?: boolean
  /** The slot a 'mark' writes, or the slot a knockout end reads. */
  readonly mark?: number
  readonly shadow?: boolean
  readonly adjust?: Adjustment
  readonly solo?: boolean
  readonly board?: { readonly rect: Rect; readonly fill: readonly [number, number, number, number] }
  readonly overlay?: { readonly color: readonly [number, number, number]; readonly opacity: number; readonly mode: number }
  readonly gradient?: {
    readonly from: readonly [number, number, number]
    readonly to: readonly [number, number, number]
    readonly opacity: number
    readonly fromAlpha: number
    readonly toAlpha: number
    readonly mode: number
    readonly style: number
    readonly reverse: boolean
    readonly line: readonly [number, number, number]
    readonly dir: readonly [number, number]
    readonly table?: readonly number[]
  }
}

export interface PrefixCheck {
  readonly cut: number
  readonly metas: number
  readonly level: number
  readonly rect: Rect
  readonly cached: boolean
  readonly pending: boolean
  readonly pixels: number
  readonly maxDiff: number
  readonly differing: number
  readonly box?: Rect | null
  readonly evicted?: number
  readonly missing?: number
  readonly prefixDiff?: number
  readonly prefixDiffering?: number
  readonly prefixBox?: Rect | null
  readonly verified?: number
  readonly mismatched?: number
  readonly worst?: unknown
}

export interface FloatMove {
  readonly dx: number
  readonly dy: number
  readonly fill: readonly [number, number, number, number] | null
  readonly inverse?: readonly number[]
}

export interface ViewState {
  readonly zoom: number
  readonly panX: number
  readonly panY: number
  readonly rotation: number
  readonly flip?: boolean
  readonly checker: Checker
  readonly background?: readonly [number, number, number]
  readonly dpr: number
  readonly selectionOffset: readonly [number, number]
  readonly hideSelection?: boolean
  readonly selectionView?: number
  readonly selectionInverse?: readonly number[] | null
  readonly cursor: { x: number; y: number; radius: number; angle?: number; roundness?: number } | null
  readonly line: { x0: number; y0: number; x1: number; y1: number } | null
  readonly artboards?: readonly Rect[]
  readonly cloneOverlay?: { readonly m: readonly number[]; readonly opacity: number; readonly invert: boolean; readonly clip: readonly [number, number, number] | null } | null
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
  setColor(profile: ColorProfileInfo | null): void
  setProof(setup: ProofSetup | null): void
  setProofLut(lut: ProofLut | null, warn: boolean): void
  readonly displaySpace: DisplaySpace
  setSelection(rect: Rect | null, bytes?: Uint8Array): void
  invalidate(id: string, rect: Rect, bounds: Rect | null, kind?: PageKind): void
  warm(ids: readonly string[]): Promise<void>
  settle(): Promise<number>
  residentRects(id: string, rect: Rect, kind?: PageKind, cover?: Rect | null): Array<{ level: number; rect: Rect }>
  uploadAt(id: string, kind: PageKind, level: number, rect: Rect, bytes: Uint8Array): void
  uploadMask(id: string, rect: Rect, bytes: Uint8Array, value: number): void
  release(id: string): void
  unpin(id: string): void
  readPixels(source: 'composite' | { layer: string }, rect: Rect): Promise<Uint8Array>
  readMask(id: string, rect: Rect): Promise<Uint8Array>
  readFilterPreview(): Promise<{ rect: Rect; rgba: Uint8Array } | null>
  checkPrefix?(): Promise<PrefixCheck | null>

  setTransform(id: string, inverse: readonly number[] | null, smooth?: boolean): void
  setHidden(id: string | null): void
  setOffset(id: string, dx: number, dy: number): void
  setFloat(move: FloatMove | null): void
  setAdjust(id: string | null, adj: Adjustment | null): void
  setFilter(id: string | null, params: FilterPreview | null): void
  bakeAdjust(id: string, rect: Rect, adj: Adjustment): void

  beginStroke(style: StrokeStyle): void
  recolorStroke(color: readonly [number, number, number]): void
  addDabs(dabs: readonly number[], shapes?: readonly number[], colors?: readonly number[]): void
  addDualDabs(dabs: readonly number[]): void
  endStroke(): Promise<Rect | null>

  attach(canvas: HTMLCanvasElement, overlay?: HTMLCanvasElement | null): void
  frame(view: ViewState): void
  destroy(): void
}

export type DisplayFactory = (width: number, height: number, composite: CompositeLoader) => DisplayBackend

export const TILE = 256
export const MAX_LEVEL = 4

export function displayLevel(zoom: number, dpr: number, maxLevel = MAX_LEVEL): number {
  return Math.max(0, Math.min(maxLevel, Math.floor(Math.log2(1 / (zoom * dpr)) + 1e-9)))
}

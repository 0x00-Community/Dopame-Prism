import type { BlurPin, Guides, IrisBlur, Rect, Rgb, Subpath, TiltShift } from '../../model/types.ts'
import type { CaFill, SelectMask } from '../types.ts'
import type { CurvePoint } from '../../model/paths.ts'
import type { Pin } from '../../model/geometry/puppet.ts'
import type { Quad, QuadMode } from '../../model/geometry/projective.ts'
import type { RemoveStroke } from '../../model/ops.ts'
import type { SelectionMode } from './tools.ts'
import type { PaintState } from './paint.ts'
import type { TextSpec } from '../../paint/text.ts'
import type { TransformParts } from '../../model/geometry/affine.ts'
import type { WarpMesh, WarpSplit } from '../../model/geometry/warp.ts'
import type { TextWarp } from '../../model/geometry/warpStyles.ts'
import type { PuppetSettings } from '../../model/geometry/puppet.ts'
import type { Coverage } from '../../model/geometry/puppetMesh.ts'

export type SelectionDraft =
  | { readonly kind: 'rect' | 'ellipse'; readonly x: number; readonly y: number; readonly w: number; readonly h: number }
  | {
      readonly kind: 'lasso' | 'polygon'
      readonly points: readonly number[]
      readonly cursor: readonly [number, number] | null
      readonly mode: SelectionMode
      readonly magnetic?: boolean
      readonly live?: readonly number[]
    }
  | { readonly kind: 'move'; readonly dx: number; readonly dy: number }
  | { readonly kind: 'customShape'; readonly subpaths: readonly import('../../model/types.ts').Subpath[]; readonly fill: Rgb }
  | { readonly kind: 'shape'; readonly shape: import('../../model/types.ts').ShapeKind; readonly x: number; readonly y: number; readonly w: number; readonly h: number; readonly radius: number; readonly sides?: number; readonly star?: number; readonly weight?: number; readonly fill: Rgb }

export interface ContentAwareScale {
  readonly amount: number
  readonly protect: string | null
  readonly skin: boolean
}

export type WarpGridChoice = 'default' | 3 | 4 | 5 | 'custom'

export interface WarpSession {
  readonly layerId: string
  readonly box: Rect
  readonly grid: WarpGridChoice
  readonly cols: number
  readonly rows: number
  readonly mesh: WarpMesh
  readonly style: TextWarp
  readonly selected: number | null
  readonly split: WarpSplit | null
}

export interface PuppetSession {
  readonly layerId: string
  readonly revision: number
  readonly cover: Coverage | null
  readonly pins: readonly Pin[]
  readonly selected: number | null
  readonly settings: PuppetSettings
  readonly showMesh: boolean
}

export interface ModalState {
  readonly removeDraft: { readonly strokes: readonly RemoveStroke[]; readonly live: boolean; readonly version: number } | null
  readonly draft: SelectionDraft | null
  readonly layerOffset: { readonly ids: readonly string[]; readonly dx: number; readonly dy: number } | null
  readonly curvature: { readonly path: string | null; readonly subpath: number; readonly points: readonly CurvePoint[] } | null
  readonly penDrag: { readonly x: number; readonly y: number; readonly hx: number; readonly hy: number } | null
  readonly pathPreview: readonly Subpath[] | null
  readonly pathAnchor: { readonly subpath: number; readonly index: number } | null
  readonly colorSamples: ReadonlyArray<readonly [number, number, number]>
  readonly adjustPick: 'black' | 'gray' | 'white' | null
  readonly cloneSource: { readonly x: number; readonly y: number } | null
  readonly cloneOffset: readonly [number, number] | null
  readonly transform:
    | (TransformParts & {
        readonly layerId: string
        readonly also?: readonly string[]
        readonly selection?: boolean
        readonly outline?: boolean
        readonly quad?: Quad
        readonly mode?: QuadMode
        readonly contentAware?: ContentAwareScale
      })
    | null
  readonly warp: WarpSession | null
  readonly puppet: PuppetSession | null
  readonly perspWarp: { readonly layerId: string; readonly mode: 'layout' | 'warp'; readonly planes: readonly import('../../model/geometry/perspectiveWarp.ts').WarpPlane[] } | null
  readonly iris: IrisBlur | null
  readonly tiltShift: TiltShift | null
  readonly fieldBlur: { readonly pins: readonly BlurPin[]; readonly selected: number } | null
  readonly caFill: CaFill | null
  readonly selectMask: SelectMask | null
  readonly filterEdit: { readonly layerId: string; readonly index: number; readonly label: string } | null
  readonly filterBlend: { readonly layerId: string; readonly index: number; readonly label: string } | null
  readonly crop: { readonly x: number; readonly y: number; readonly w: number; readonly h: number } | null
  readonly perspCrop: Quad | null
  readonly artboardDraft: { readonly id: string | null; readonly rect: Rect } | null
  readonly textEdit: { readonly layerId: string | null; readonly spec: TextSpec; readonly mask?: boolean; readonly sel?: readonly [number, number] } | null
  readonly typePathDrag: { readonly layerId: string; readonly spec: TextSpec } | null
  readonly ruler: { readonly x0: number; readonly y0: number; readonly x1: number; readonly y1: number } | null
  readonly samplers: ReadonlyArray<{ readonly x: number; readonly y: number }>
  readonly guideDrag: { readonly axis: 'h' | 'v'; readonly pos: number; readonly from?: { readonly axis: 'h' | 'v'; readonly index: number } } | null
  readonly guideSelected: { readonly doc: string; readonly axis: 'h' | 'v'; readonly index: number; readonly pos: number } | null
  readonly guidePreview: { readonly doc: string; readonly guides: Guides } | null
  readonly activePath: string | null
  readonly penSubpath: number | null
  readonly noteSelected: number | null
  readonly docStatus: string | null
  readonly docUi: Readonly<Record<string, DocUiState>>
}

export const DOC_UI_KEYS = [
  'transform',
  'warp',
  'puppet',
  'perspWarp',
  'caFill',
  'removeDraft',
  'iris',
  'tiltShift',
  'fieldBlur',
  'crop',
  'perspCrop',
  'textEdit',
  'draft',
  'penSubpath',
  'curvature',
  'activePath',
  'pathAnchor',
  'penDrag',
  'pathPreview',
  'docStatus',
  'ruler',
  'samplers',
  'cloneSource',
  'cloneOffset',
  'cloneXf',
  'cloneSlot',
  'cloneSlots',
  'guideSelected',
  'noteSelected',
] as const satisfies readonly (keyof (ModalState & PaintState))[]

export type DocUiKey = (typeof DOC_UI_KEYS)[number]

export type DocUiState = Pick<ModalState & PaintState, DocUiKey>

export const MODAL_DEFAULTS: ModalState = {
  removeDraft: null,
  draft: null,
  layerOffset: null,
  curvature: null,
  penDrag: null,
  pathPreview: null,
  pathAnchor: null,
  colorSamples: [],
  adjustPick: null,
  cloneSource: null,
  cloneOffset: null,
  transform: null,
  warp: null,
  puppet: null,
  perspWarp: null,
  iris: null,
  tiltShift: null,
  fieldBlur: null,
  caFill: null,
  selectMask: null,
  filterEdit: null,
  filterBlend: null,
  crop: null,
  perspCrop: null,
  artboardDraft: null,
  textEdit: null,
  typePathDrag: null,
  ruler: null,
  samplers: [],
  guideDrag: null,
  guideSelected: null,
  guidePreview: null,
  activePath: null,
  penSubpath: null,
  noteSelected: null,
  docStatus: null,
  docUi: {},
}

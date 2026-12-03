import type { ArtboardBackground, BlendMode, Rgb3, ShapeStrokeWire, TextCharacter, TextParagraph } from '../../model/types.ts'
import { DEFAULT_GRADIENT, type GradientDef, type GradientInterpolation, type GradientKind } from '../../model/gradient.ts'
import type { TextAlign, TextStyle } from '../../paint/text.ts'

export type ToolId = 'move' | 'artboard' | 'marquee' | 'ellipse' | 'rowMarquee' | 'columnMarquee' | 'lasso' | 'polygon' | 'magneticLasso' | 'objectSelection' | 'quickSelection' | 'wand' | 'crop' | 'perspectiveCrop' | 'pen' | 'freeformPen' | 'curvaturePen' | 'addAnchor' | 'deleteAnchor' | 'convertPoint' | 'type' | 'typeMask' | 'verticalType' | 'verticalTypeMask' | 'pathSelect' | 'directSelect' | 'rectangle' | 'roundedRect' | 'ellipseShape' | 'triangleShape' | 'polygonShape' | 'lineShape' | 'customShape' | 'eyedropper' | 'note' | 'count' | 'colorSampler' | 'ruler' | 'brush' | 'pencil' | 'colorReplace' | 'mixer' | 'spotHealing' | 'remove' | 'healing' | 'patch' | 'contentAwareMove' | 'redEye' | 'cloneStamp' | 'patternStamp' | 'historyBrush' | 'dodge' | 'burn' | 'sponge' | 'blur' | 'sharpen' | 'smudge' | 'eraser' | 'backgroundEraser' | 'magicEraser' | 'bucket' | 'gradient' | 'hand' | 'rotateView' | 'zoom'

export function isTypeTool(tool: ToolId): boolean {
  return tool === 'type' || tool === 'typeMask' || tool === 'verticalType' || tool === 'verticalTypeMask'
}

export function isVerticalTypeTool(tool: ToolId): boolean {
  return tool === 'verticalType' || tool === 'verticalTypeMask'
}

export function isTypeMaskTool(tool: ToolId): boolean {
  return tool === 'typeMask' || tool === 'verticalTypeMask'
}

export type SelectionMode = 'replace' | 'add' | 'subtract' | 'intersect'

export interface SelectSettings {
  mode: SelectionMode
  feather: number
  antialias: boolean
  style: 'normal' | 'ratio' | 'size'
  styleW: number
  styleH: number
}

export interface WandSettings {
  tolerance: number
  contiguous: boolean
  allLayers: boolean
  enhanceEdge: boolean
}

export interface ObjectSelectSettings {
  readonly mode: 'rect' | 'lasso'
  readonly hardEdge: boolean
  readonly objectSubtract: boolean
}

export interface BucketSettings {
  tolerance: number
  contiguous: boolean
  allLayers: boolean
  opacity: number
  mode: BlendMode
  antialias: boolean
}

export interface GradientSettings {
  kind: GradientKind
  def: GradientDef
  opacity: number
  reverse: boolean
  mode: BlendMode
  dither: boolean
  interpolation?: GradientInterpolation
}

export interface ToolsState {
  readonly tool: ToolId
  readonly toolPresetsVersion: number
  readonly activeToolPreset: string | null
  readonly toolPresetsCurrentOnly: boolean
  readonly customShape: string
  readonly bucket: BucketSettings
  readonly magicEraser: BucketSettings & { readonly antialias: boolean }
  readonly shapeRadius: number
  readonly triangleRadius: number
  readonly shapeSides: number
  readonly shapeStar: number
  readonly lineWeight: number
  readonly shapeFill: Rgb3 | null | 'foreground'
  readonly shapeStroke: ShapeStrokeWire | null
  readonly gradient: GradientSettings
  readonly select: SelectSettings
  readonly wand: WandSettings
  readonly objectSel: ObjectSelectSettings
  readonly modifyKind: 'expand' | 'contract' | 'border' | 'smooth'
  readonly magnetic: { readonly width: number; readonly contrast: number; readonly frequency: number }
  readonly eyedropper: { readonly size: number; readonly source: 'all' | 'layer' }
  readonly moveOptions: { readonly auto: boolean; readonly target: 'layer' | 'group' }
  readonly zoomOut: boolean
  readonly cropRatio: string
  readonly cropDelete: boolean
  readonly typeSettings: {
    readonly family: string
    readonly style: TextStyle
    readonly size: number
    readonly align: TextAlign
    readonly leading?: number
    readonly tracking?: number
    readonly justify?: boolean
    readonly aa?: import('../../paint/text.ts').AntialiasMode
    readonly character?: Omit<TextCharacter, 'font' | 'size' | 'color' | 'tracking'>
    readonly paragraph?: TextParagraph
  }
  readonly artboardOptions: { readonly background: ArtboardBackground; readonly color: readonly [number, number, number] }
  readonly quickMaskOptions: { readonly color: readonly [number, number, number]; readonly opacity: number; readonly selected_areas: boolean }
  readonly perspSize: { readonly w: number; readonly h: number } | null
}

export const TOOLS_DEFAULTS: ToolsState = {
  tool: 'brush',
  toolPresetsVersion: 0,
  activeToolPreset: null,
  toolPresetsCurrentOnly: true,
  customShape: 'heart',
  bucket: { tolerance: 32, contiguous: true, allLayers: false, opacity: 1, mode: 'normal', antialias: true },
  magicEraser: { tolerance: 32, contiguous: true, allLayers: false, opacity: 1, antialias: true, mode: 'normal' },
  shapeRadius: 0,
  triangleRadius: 0,
  shapeSides: 5,
  shapeStar: 0,
  lineWeight: 4,
  shapeFill: 'foreground',
  shapeStroke: null,
  gradient: { kind: 'linear', def: DEFAULT_GRADIENT, opacity: 1, reverse: false, mode: 'normal', dither: true, interpolation: 'perceptual' },
  select: { mode: 'replace', feather: 0, antialias: true, style: 'normal', styleW: 1, styleH: 1 },
  wand: { tolerance: 32, contiguous: true, allLayers: false, enhanceEdge: false },
  objectSel: { mode: 'rect', hardEdge: false, objectSubtract: true },
  modifyKind: 'expand',
  magnetic: { width: 10, contrast: 10, frequency: 57 },
  eyedropper: { size: 1, source: 'all' },
  moveOptions: { auto: false, target: 'layer' },
  zoomOut: false,
  cropRatio: 'free',
  cropDelete: true,
  typeSettings: { family: 'Helvetica', style: 'Regular', size: 72, align: 'left' },
  artboardOptions: { background: 'white', color: [255, 255, 255] },
  quickMaskOptions: { color: [255, 0, 0], opacity: 0.5, selected_areas: false },
  perspSize: null,
}

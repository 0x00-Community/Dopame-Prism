import type { CaFill, Measurement, MeasureScale, PurgeKind, SelectMask } from './types.ts'
import type { RemoveStroke, ReplaceMode, SpotHealType } from '../model/ops.ts'
import type { ProofSetup } from '../model/colorProfile.ts'
import { type CmykProof, DEFAULT_CMYK_PROOF, type ProofProfile } from '../model/proofLut.ts'
import type { BlendMode } from '../model/types.ts'
import { NO_SYMMETRY, type SymmetrySettings } from '../paint/symmetry.ts'
import type { DualModeId } from '../paint/dualBrush.ts'
import { DEFAULT_PREFS, type Preferences } from '../platform/prefs.ts'
import type { CustomShape } from './presets/customShapes.ts'
import type { Guides } from '../model/types.ts'
import { useSyncExternalStore } from 'react'
import type { ProfilePolicy } from '../model/colorProfile.ts'
import type { DocumentSession } from '../session/session.ts'
import type { TransformParts } from '../model/geometry/affine.ts'
import type { Quad, QuadMode } from '../model/geometry/projective.ts'
import type { WarpStyle } from '../model/geometry/warp.ts'
import type { AngleControl, DynControl, DynTarget } from '../paint/dabs.ts'
import type { BrushPreset } from './presets/brushPresets.ts'
import type { BrushTip } from './presets/brushTips.ts'
import type { Pin } from '../model/geometry/puppet.ts'
import { BUILT_IN_PATTERNS, type Pattern } from '../model/patterns.ts'
import { loadExtras } from '../platform/toolbarPrefs.ts'
import type { TextAlign, TextSpec, TextStyle } from '../paint/text.ts'
import type { Rgb3, ShapeStrokeWire } from '../model/types.ts'
import type { CurvePoint } from '../model/paths.ts'
import type { ArtboardBackground, CompatReport, JournalEntry, MacroSelection, MacroSet, Rect, Rgb, Subpath, FilterPreview, FilterUi, TiltShift, IrisBlur, BlurPin } from '../model/types.ts'
import { DEFAULT_GRADIENT, type GradientDef, type GradientInterpolation, type GradientKind } from '../model/gradient.ts'

export interface SnapTargets {
  readonly guides: boolean
  readonly grid: boolean
  readonly layers: boolean
  readonly bounds: boolean
}

export type ScreenMode = 'standard' | 'menuBar' | 'full'

export const SCREEN_MODES: readonly ScreenMode[] = ['standard', 'menuBar', 'full']

export interface CloneXf {
  readonly scaleX: number
  readonly scaleY: number
  readonly angle: number
  readonly link: boolean
}

export type LayerFilterKind = 'pixel' | 'adjustment' | 'type' | 'shape' | 'smart'

export interface LayerFilter {
  readonly mode: 'kind' | 'name' | 'selected' | 'color'
  readonly kinds: readonly LayerFilterKind[]
  readonly name: string
  readonly color?: string
  readonly on: boolean
}

export interface CloneOverlay {
  readonly show: boolean
  readonly opacity: number
  readonly clipped: boolean
  readonly autoHide: boolean
  readonly invert: boolean
}

export const IDENTITY_CLONE_XF: CloneXf = { scaleX: 100, scaleY: 100, angle: 0, link: true }

export interface CloneSlotState {
  readonly source: { readonly x: number; readonly y: number } | null
  readonly offset: readonly [number, number] | null
  readonly xf: CloneXf
}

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

export interface CanvasMenuTarget {
  readonly x: number
  readonly y: number
  readonly cssX: number
  readonly cssY: number
  readonly inside: boolean
  readonly guide: { readonly axis: 'h' | 'v'; readonly index: number } | null
  readonly layers: readonly string[] | null
}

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
  | { readonly kind: 'customShape'; readonly subpaths: readonly import('../model/types.ts').Subpath[]; readonly fill: Rgb }
  | { readonly kind: 'shape'; readonly shape: import('../model/types.ts').ShapeKind; readonly x: number; readonly y: number; readonly w: number; readonly h: number; readonly radius: number; readonly sides?: number; readonly star?: number; readonly weight?: number; readonly fill: Rgb }

export type PaintMode = BlendMode | 'behind' | 'clear'

export interface MixerSettings {
  readonly wet: number
  readonly load: number
  readonly mix: number
  readonly flow: number
  readonly loadEach: boolean
  readonly sampleAll: boolean
}

export interface BrushSettings {
  size: number
  hardness: number
  opacity: number
  flow: number
  angle: number
  roundness: number
  spacing: number
  scattering: boolean
  scatter: number
  bothAxes: boolean
  count: number
  countJitter: number
  dynamics: boolean
  sizeJitter: number
  minDiameter: number
  angleJitter: number
  roundnessJitter: number
  minRoundness: number
  transfer: boolean
  flowJitter: number
  minFlow: number
  opacityJitter: number
  minOpacity: number
  sizeControl: DynControl
  angleControl: AngleControl
  roundnessControl: DynControl
  opacityControl: DynControl
  flowControl: DynControl
  fadeSteps: Readonly<Record<DynTarget, number>>
  pressureSize: boolean
  pressureOpacity: boolean
  colorDynamics: boolean
  fgBgJitter: number
  hueJitter: number
  saturationJitter: number
  brightnessJitter: number
  purity: number
  colorPerTip: boolean
  tip: string | null
  texture: boolean
  texturePattern: string | null
  textureScale: number
  textureDepth: number
  textureInvert: boolean
  textureBrightness: number
  textureContrast: number
  textureMode: 'multiply' | 'subtract'
  textureEachTip: boolean
  noise: boolean
  wetEdges?: boolean
  smoothing: number
  smoothPulled: boolean
  smoothCatchUp: boolean
  smoothCatchUpEnd: boolean
  smoothZoom: boolean
  paintMode: PaintMode
  airbrush: boolean
  flipX: boolean
  flipY: boolean
  flipXJitter: boolean
  flipYJitter: boolean
  dualBrush: boolean
  dualTip: string | null
  dualSize: number
  dualSpacing: number
  dualScatter: number
  dualBothAxes: boolean
  dualCount: number
  dualMode: DualModeId
  pose: boolean
  poseTiltX: number
  poseTiltY: number
  poseOverrideTilt: boolean
  posePressure: number
  poseOverridePressure: boolean
  poseRotation: number
  poseOverrideRotation: boolean
}

export const NO_SCATTER = {
  scattering: false,
  scatter: 0,
  bothAxes: false,
  count: 1,
  countJitter: 0,
  dynamics: false,
  sizeJitter: 0,
  minDiameter: 0,
  angleJitter: 0,
  roundnessJitter: 0,
  minRoundness: 0.25,
  transfer: false,
  flowJitter: 0,
  minFlow: 0,
  opacityJitter: 0,
  minOpacity: 0,
  sizeControl: 'off',
  angleControl: 'off',
  roundnessControl: 'off',
  opacityControl: 'off',
  flowControl: 'off',
  fadeSteps: { size: 25, angle: 25, roundness: 25, opacity: 25, flow: 25 },
  pressureSize: false,
  pressureOpacity: false,
  colorDynamics: false,
  fgBgJitter: 0,
  hueJitter: 0,
  saturationJitter: 0,
  brightnessJitter: 0,
  purity: 0,
  colorPerTip: true,
  tip: null,
  texture: false,
  texturePattern: 'noise',
  textureScale: 1,
  textureDepth: 1,
  textureInvert: false,
  textureBrightness: 0,
  textureContrast: 0,
  textureMode: 'multiply',
  textureEachTip: true,
  noise: false,
  smoothing: 0,
  smoothPulled: false,
  smoothCatchUp: true,
  smoothCatchUpEnd: false,
  smoothZoom: true,
  paintMode: 'normal',
  airbrush: false,
  flipX: false,
  flipY: false,
  flipXJitter: false,
  flipYJitter: false,
  dualBrush: false,
  dualTip: null,
  dualSize: 25,
  dualSpacing: 0.5,
  dualScatter: 0,
  dualBothAxes: false,
  dualCount: 1,
  dualMode: 'multiply',
  pose: false,
  poseTiltX: 0,
  poseTiltY: 0,
  poseOverrideTilt: false,
  posePressure: 1,
  poseOverridePressure: false,
  poseRotation: 0,
  poseOverrideRotation: false,
} as const

export interface BucketSettings {
  tolerance: number
  contiguous: boolean
  allLayers: boolean
  opacity: number
  mode: BlendMode
  antialias: boolean
}

export interface ColorReplaceSettings {
  readonly mode: ReplaceMode
  readonly sampling: 'continuous' | 'once' | 'swatch'
  readonly limits: 'contiguous' | 'discontiguous'
  readonly tolerance: number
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

export interface AppState {
  readonly gpuAdapter: string | null
  readonly cpu: boolean
  readonly gpuError: string | null
  readonly backend: { runtime: string; worker: string; ram: number } | null
  readonly docs: readonly DocumentSession[]
  readonly activeDoc: string | null
  readonly tool: ToolId
  readonly fg: Rgb
  readonly toolPresetsVersion: number
  readonly activeToolPreset: string | null
  readonly toolPresetsCurrentOnly: boolean
  readonly penSeen: boolean
  readonly userBrushes: readonly BrushPreset[]
  readonly userShapes: readonly CustomShape[]
  readonly shortcuts: Readonly<Record<string, string>>
  readonly prefs: Preferences
  readonly customShape: string
  readonly brushTips: readonly BrushTip[]
  readonly picker: { readonly title: string; readonly color: Rgb; readonly pick: (c: Rgb) => void; readonly live: boolean } | null
  readonly bg: Rgb
  readonly brush: BrushSettings
  readonly eraser: BrushSettings
  readonly tone: { readonly range: 'shadows' | 'midtones' | 'highlights'; readonly exposure: number; readonly sponge: 'saturate' | 'desaturate'; readonly spongeFlow: number }
  readonly focus: { readonly blur: number; readonly sharpen: number; readonly smudge: number; readonly finger: boolean; readonly protect: boolean; readonly sampleAll: boolean }
  readonly bucket: BucketSettings
  readonly bgEraser: { readonly sampling: 'continuous' | 'once'; readonly limits: 'contiguous' | 'discontiguous'; readonly tolerance: number; readonly protect: boolean }
  readonly magicEraser: BucketSettings & { readonly antialias: boolean }
  readonly patch: { readonly mode: 'source' | 'destination' }
  readonly colorReplace: ColorReplaceSettings
  readonly caMove: 'move' | 'extend'
  readonly spot: { readonly type: SpotHealType; readonly sampleAll: boolean }
  readonly remove: { readonly sampleAll: boolean; readonly eachStroke: boolean }
  readonly removeDraft: { readonly strokes: readonly RemoveStroke[]; readonly live: boolean; readonly version: number } | null
  readonly patternStamp: { readonly patternId: string | null; readonly aligned: boolean }
  readonly magnetic: { readonly width: number; readonly contrast: number; readonly frequency: number }
  readonly redEye: { readonly pupil: number; readonly darken: number }
  readonly shapeRadius: number
  readonly triangleRadius: number
  readonly shapeSides: number
  readonly shapeStar: number
  readonly lineWeight: number
  readonly shapeFill: Rgb3 | null | 'foreground'
  readonly shapeStroke: ShapeStrokeWire | null
  readonly gradient: GradientSettings
  readonly gradientPresets: readonly GradientDef[]
  readonly select: SelectSettings
  readonly wand: WandSettings
  readonly objectSel: ObjectSelectSettings
  readonly draft: SelectionDraft | null
  readonly layerOffset: { readonly ids: readonly string[]; readonly dx: number; readonly dy: number } | null
  readonly activePath: string | null
  readonly penSubpath: number | null
  readonly curvature: { readonly path: string | null; readonly subpath: number; readonly points: readonly CurvePoint[] } | null
  readonly modifyKind: 'expand' | 'contract' | 'border' | 'smooth'
  readonly colorSamples: ReadonlyArray<readonly [number, number, number]>
  readonly adjustPick: 'black' | 'gray' | 'white' | null
  readonly penDrag: { readonly x: number; readonly y: number; readonly hx: number; readonly hy: number } | null
  readonly pathPreview: readonly Subpath[] | null
  readonly pathAnchor: { readonly subpath: number; readonly index: number } | null
  readonly flyout: string | null
  readonly groupTool: Readonly<Record<string, ToolId>>
  readonly cloneSource: { readonly x: number; readonly y: number } | null
  readonly cloneOffset: readonly [number, number] | null
  readonly cloneXf: CloneXf
  readonly layerFilter: LayerFilter
  readonly layerFilterFocus: boolean
  readonly textStylesVersion: number
  readonly activeTextStyle: { readonly character?: string; readonly paragraph?: string }
  readonly cloneOverlay: CloneOverlay
  readonly cloneSlot: number
  readonly cloneSlots: readonly (CloneSlotState | null)[]
  readonly cloneAligned: boolean
  readonly toolbarExtras: readonly string[]
  readonly dialog:
    | 'editToolbar'
    | 'newBrushPreset'
    | 'defineBrush'
    | 'warpText'
    | 'grayscale'
    | 'strokePath'
    | 'new'
    | 'about'
    | 'saveChanges'
    | 'newWorkspace'
    | 'autoAlign'
    | 'autoBlend'
    | 'scaleEffects'
    | 'globalLight'
    | 'measureScale'
    | 'purge'
    | 'statistics'
    | 'indexedColor'
    | 'colorTable'
    | 'duotone'
    | 'bitmap'
    | 'newToolPreset'
    | 'fitImage'
    | 'exportAs'
    | 'saveCopy'
    | 'colorSettings'
    | 'search'
    | 'fileInfo'
    | 'exportLayers'
    | 'newArtboard'
    | 'exportArtboards'
    | 'imageProcessor'
    | 'compsToFiles'
    | 'batch'
    | 'contactSheet'
    | 'loadStack'
    | 'saveForWeb'
    | 'photomerge'
    | 'mergeHdr'
    | 'variables'
    | 'conditionalMode'
    | 'deleteWorkspace'
    | 'imageSize'
    | 'canvasSize'
    | 'feather'
    | 'saveSelection'
    | 'colorRange'
    | 'modifySelection'
    | 'strokeSelection'
    | 'loadSelection'
    | 'levels'
    | 'hueSaturation'
    | 'threshold'
    | 'curves'
    | 'brightnessContrast'
    | 'posterize'
    | 'exposure'
    | 'vibrance'
    | 'colorBalance'
    | 'blackWhite'
    | 'gradientMap'
    | 'photoFilter'
    | 'fade'
    | 'newAction'
    | 'channelMixer'
    | 'selectiveColor'
    | 'replaceColor'
    | 'mosaic'
    | 'crystallize'
    | 'median'
    | 'surfaceBlur'
    | 'shadowsHighlights'
    | 'cameraRaw'
    | 'gradientEditor'
    | 'smartSharpen'
    | 'reduceNoise'
    | 'colorHalftone'
    | 'matchColor'
    | 'applyImage'
    | 'calculations'
    | 'channelOptions'
    | 'hdrToning'
    | 'lensCorrection'
    | 'radialBlur'
    | 'lensBlur'
    | 'maskRemove'
    | 'mezzotint'
    | 'focusArea'
    | 'colorLookup'
    | 'smartBlur'
    | 'filterGallery'
    | 'defringe'
    | 'oilPaint'
    | 'wind'
    | 'offset'
    | 'dustScratches'
    | 'traceContour'
    | 'tiles'
    | 'custom'
    | 'fibers'
    | 'lensFlare'
    | 'hsbHsl'
    | 'pointillize'
    | 'wave'
    | 'zigzag'
    | 'gaussianBlur'
    | 'unsharpMask'
    | 'addNoise'
    | 'newGuide'
    | 'editGuide'
    | 'newGuideLayout'
    | 'deInterlace'
    | 'shear'
    | 'displace'
    | 'shapeBlur'
    | 'extrude'
    | 'lightingEffects'
    | 'tree'
    | 'pictureFrame'
    | 'flame'
    | 'defineShape'
    | 'keyboardShortcuts'
    | 'preferences'
    | 'fill'
    | 'trim'
    | 'rotateArbitrary'
    | 'boxBlur'
    | 'motionBlur'
    | 'highPass'
    | 'minimum'
    | 'maximum'
    | 'emboss'
    | 'twirl'
    | 'pinch'
    | 'spherize'
    | 'polar'
    | 'ripple'
    | 'compat'
    | 'profileMismatch'
    | 'assignProfile'
    | 'convertProfile'
    | 'proofSetup'
    | 'selectAndMask'
    | 'liquify'
    | 'recover'
    | 'layerStyle'
    | null
  readonly stylePage: import('../model/styles.ts').StylePage
  readonly menu: string | null
  readonly status: string
  readonly notice: { readonly kind: 'refusal' | 'info'; readonly text: string; readonly id: number } | null
  readonly hud: boolean
  readonly rulers: boolean
  readonly showGuides: boolean
  readonly showNotes: boolean
  readonly measurements: readonly Measurement[]
  readonly purgeKind: PurgeKind
  readonly measureScale: MeasureScale
  readonly showCount: boolean
  readonly noteSelected: number | null
  readonly countGroup: number
  readonly noteAuthor: string
  readonly channelOptionsFor: string | null
  readonly quickMaskOptions: { readonly color: readonly [number, number, number]; readonly opacity: number; readonly selected_areas: boolean }
  readonly extras: boolean
  readonly showLayerEdges: boolean
  readonly showSelectionEdges: boolean
  readonly showTargetPath: boolean
  readonly snap: boolean
  readonly patterns: readonly Pattern[]
  readonly showGrid: boolean
  readonly proofSetup: ProofSetup
  readonly proofColors: boolean
  readonly cmykProof: CmykProof
  readonly gamutWarning: boolean
  readonly proofProfiles: readonly ProofProfile[]
  readonly workingCmyk: string | null
  readonly pixelGrid: boolean
  readonly snapTo: SnapTargets
  readonly screenMode: ScreenMode
  readonly panelsHidden: boolean
  readonly workspace: string
  readonly gridSpacing: number
  readonly gridSubdivisions: number
  readonly lockGuides: boolean
  readonly samplers: ReadonlyArray<{ readonly x: number; readonly y: number }>
  readonly ruler: { readonly x0: number; readonly y0: number; readonly x1: number; readonly y1: number } | null
  readonly guideDrag: { readonly axis: 'h' | 'v'; readonly pos: number; readonly from?: { readonly axis: 'h' | 'v'; readonly index: number } } | null
  readonly guideSelected: { readonly doc: string; readonly axis: 'h' | 'v'; readonly index: number; readonly pos: number } | null
  readonly guidePreview: Guides | null
  readonly pointerHud: { readonly lines: readonly string[]; readonly x: number; readonly y: number } | null
  readonly transform:
    | (TransformParts & {
        readonly layerId: string
        readonly also?: readonly string[]
        readonly selection?: boolean
        readonly outline?: boolean
        readonly quad?: Quad
        readonly mode?: QuadMode
        readonly contentAware?: boolean
      })
    | null
  readonly activeComp: number | null
  readonly tiltShift: TiltShift | null
  readonly iris: IrisBlur | null
  readonly fieldBlur: { readonly pins: readonly BlurPin[]; readonly selected: number } | null
  readonly caFill: CaFill | null
  readonly selectMask: SelectMask | null
  readonly perspWarp: { readonly layerId: string; readonly mode: 'layout' | 'warp'; readonly planes: readonly import('../model/geometry/perspectiveWarp.ts').WarpPlane[] } | null
  readonly puppet: { readonly layerId: string; readonly pins: readonly Pin[]; readonly selected: number | null } | null
  readonly filterEdit: { readonly layerId: string; readonly index: number; readonly label: string } | null
  readonly lastFilter: { readonly filter: FilterPreview; readonly ui: FilterUi | null } | null
  readonly warp: { readonly layerId: string; readonly box: Rect; readonly points: readonly number[]; readonly style: WarpStyle; readonly bend: number } | null
  readonly typeSettings: {
    readonly family: string
    readonly style: TextStyle
    readonly size: number
    readonly align: TextAlign
    readonly leading?: number
    readonly tracking?: number
    readonly justify?: boolean
    readonly aa?: import('../paint/text.ts').AntialiasMode
  }
  readonly textEdit: { readonly layerId: string | null; readonly spec: TextSpec; readonly mask?: boolean; readonly sel?: readonly [number, number] } | null
  readonly crop: { readonly x: number; readonly y: number; readonly w: number; readonly h: number } | null
  readonly perspCrop: Quad | null
  readonly artboardDraft: { readonly id: string | null; readonly rect: Rect } | null
  readonly artboardOptions: { readonly background: ArtboardBackground; readonly color: readonly [number, number, number] }
  readonly perspSize: { readonly w: number; readonly h: number } | null
  readonly cropDelete: boolean
  readonly eyedropper: { readonly size: number; readonly source: 'all' | 'layer' }
  readonly moveOptions: { readonly auto: boolean; readonly target: 'layer' | 'group' }
  readonly zoomOut: boolean
  readonly eraserMode: 'brush' | 'pencil'
  readonly symmetry: SymmetrySettings
  readonly pencilAutoErase: boolean
  readonly mixer: MixerSettings
  readonly eraseToHistory: boolean
  readonly cropRatio: string
  readonly canvasMenu: { readonly x: number; readonly y: number; readonly target: CanvasMenuTarget } | null
  readonly compat: { readonly file: string; readonly action: 'open' | 'save'; readonly report: CompatReport } | null
  readonly selectionView: number
  readonly profileMismatch: { readonly file: string; readonly embedded: string; readonly resolve: (policy: ProfilePolicy | null) => void } | null
  readonly journals: readonly JournalEntry[]
  readonly panels: {
    readonly color: boolean
    readonly properties: boolean
    readonly layers: boolean
    readonly history: boolean
    readonly navigator: boolean
    readonly info: boolean
    readonly histogram: boolean
    readonly type: boolean
    readonly brush: boolean
    readonly comps: boolean
    readonly notes: boolean
    readonly toolPresets: boolean
    readonly cloneSource: boolean
    readonly gradients: boolean
    readonly patterns: boolean
    readonly shapes: boolean
    readonly glyphs: boolean
    readonly textStyles: boolean
    readonly measure: boolean
  }
  readonly tabs: Readonly<Record<string, number>>
  readonly macros: readonly MacroSet[]
  readonly macroSelection: MacroSelection | null
  readonly macroRecording: string | null
  readonly macroPlaying: string | null
}

type Listener = () => void

class Store {
  #state: AppState = {
    gpuAdapter: null,
    cpu: false,
    gpuError: null,
    backend: null,
    docs: [],
    activeDoc: null,
    toolbarExtras: loadExtras(),
    tool: 'brush',
    fg: [0, 0, 0],
    toolPresetsVersion: 0,
    activeToolPreset: null,
    toolPresetsCurrentOnly: true,
    penSeen: false,
    userBrushes: [],
    userShapes: [],
    shortcuts: {},
    prefs: DEFAULT_PREFS,
    customShape: 'heart',
    brushTips: [],
    picker: null,
    bg: [255, 255, 255],
    brush: { size: 30, hardness: 0.8, opacity: 1, flow: 1, angle: 0, roundness: 1, spacing: 0.25, ...NO_SCATTER },
    eraser: { size: 50, hardness: 0.5, opacity: 1, flow: 1, angle: 0, roundness: 1, spacing: 0.25, ...NO_SCATTER },
    tone: { range: 'midtones', exposure: 0.5, sponge: 'desaturate', spongeFlow: 0.5 },
    focus: { blur: 0.5, sharpen: 0.5, smudge: 0.5, finger: false, protect: true, sampleAll: false },
    bucket: { tolerance: 32, contiguous: true, allLayers: false, opacity: 1, mode: 'normal', antialias: true },
    bgEraser: { sampling: 'continuous', limits: 'contiguous', tolerance: 128, protect: false },
    magicEraser: { tolerance: 32, contiguous: true, allLayers: false, opacity: 1, antialias: true, mode: 'normal' },
    patch: { mode: 'source' },
    caMove: 'move',
    spot: { type: 'content_aware', sampleAll: false },
    remove: { sampleAll: false, eachStroke: true },
    removeDraft: null,
    patternStamp: { patternId: null, aligned: true },
    magnetic: { width: 10, contrast: 10, frequency: 57 },
    colorReplace: { mode: 'color', sampling: 'continuous', limits: 'contiguous', tolerance: 30 },
    redEye: { pupil: 50, darken: 50 },
    shapeRadius: 0,
    triangleRadius: 0,
    shapeSides: 5,
    shapeStar: 0,
    lineWeight: 4,
    shapeFill: 'foreground',
    shapeStroke: null,
    gradient: { kind: 'linear', def: DEFAULT_GRADIENT, opacity: 1, reverse: false, mode: 'normal', dither: true, interpolation: 'perceptual' },
    gradientPresets: [],
    select: { mode: 'replace', feather: 0, antialias: true, style: 'normal', styleW: 1, styleH: 1 },
    wand: { tolerance: 32, contiguous: true, allLayers: false, enhanceEdge: false },
    objectSel: { mode: 'rect', hardEdge: false, objectSubtract: true },
    draft: null,
    layerOffset: null,
    activePath: null,
    penSubpath: null,
    curvature: null,
    modifyKind: 'expand',
    colorSamples: [],
    adjustPick: null,
    penDrag: null,
    pathPreview: null,
    pathAnchor: null,
    flyout: null,
    groupTool: {},
    cloneSource: null,
    cloneOffset: null,
    cloneXf: IDENTITY_CLONE_XF,
    layerFilter: { mode: 'kind', kinds: [], name: '', on: true },
    layerFilterFocus: false,
    textStylesVersion: 0,
    activeTextStyle: {},
    cloneOverlay: { show: true, opacity: 100, clipped: true, autoHide: true, invert: false },
    cloneSlot: 0,
    cloneSlots: [null, null, null, null, null],
    cloneAligned: true,
    dialog: null,
    stylePage: 'blending',
    menu: null,
    status: 'Starting…',
    notice: null,
    hud: false,
    rulers: true,
    showGuides: true,
    showNotes: true,
    measurements: [],
    purgeKind: 'all',
    measureScale: { pixels: 1, length: 1, units: 'pixels' },
    showCount: true,
    noteSelected: null,
    countGroup: 0,
    noteAuthor: '',
    channelOptionsFor: null,
    quickMaskOptions: { color: [255, 0, 0], opacity: 0.5, selected_areas: false },
    extras: true,
    showLayerEdges: false,
    showSelectionEdges: true,
    showTargetPath: true,
    snap: true,
    patterns: BUILT_IN_PATTERNS,
    showGrid: false,
    proofSetup: 'cmyk',
    proofColors: false,
    cmykProof: DEFAULT_CMYK_PROOF,
    gamutWarning: false,
    proofProfiles: [],
    workingCmyk: null,
    pixelGrid: true,
    snapTo: { guides: true, grid: true, layers: true, bounds: true },
    screenMode: 'standard',
    panelsHidden: false,
    workspace: 'Essentials',
    gridSpacing: 100,
    gridSubdivisions: 4,
    lockGuides: false,
    guideDrag: null,
    guideSelected: null,
    guidePreview: null,
    pointerHud: null,
    ruler: null,
    samplers: [],
    transform: null,
    warp: null,
    filterEdit: null,
    activeComp: null,
    tiltShift: null,
    iris: null,
    fieldBlur: null,
    caFill: null,
    selectMask: null,
    perspWarp: null,
    puppet: null,
    lastFilter: null,
    crop: null,
    perspCrop: null,
    artboardDraft: null,
    artboardOptions: { background: 'white', color: [255, 255, 255] },
    perspSize: null,
    cropDelete: true,
    eyedropper: { size: 1, source: 'all' },
    moveOptions: { auto: false, target: 'layer' },
    zoomOut: false,
    eraserMode: 'brush',
    symmetry: NO_SYMMETRY,
    pencilAutoErase: false,
    mixer: { wet: 0.1, load: 0.5, mix: 0.5, flow: 1, loadEach: true, sampleAll: false },
    eraseToHistory: false,
    cropRatio: 'free',
    canvasMenu: null,
    compat: null,
    profileMismatch: null,
    selectionView: 0,
    journals: [],
    typeSettings: { family: 'Helvetica', style: 'Regular', size: 72, align: 'left' },
    textEdit: null,
    panels: { color: true, properties: true, layers: true, history: false, navigator: false, info: false, histogram: false, type: false, brush: false, comps: false, notes: false, measure: false, toolPresets: false, cloneSource: false, gradients: false, patterns: false, shapes: false, glyphs: false, textStyles: false },
    tabs: {},
    macros: [],
    macroSelection: null,
    macroRecording: null,
    macroPlaying: null,
  }
  readonly #listeners = new Set<Listener>()

  get state(): AppState {
    return this.#state
  }

  set(patch: Partial<AppState> | ((state: AppState) => Partial<AppState>)): void {
    const next = typeof patch === 'function' ? patch(this.#state) : patch
    this.#state = { ...this.#state, ...next }
    for (const listener of this.#listeners) listener()
  }

  subscribe = (listener: Listener): (() => void) => {
    this.#listeners.add(listener)
    return () => this.#listeners.delete(listener)
  }

  get doc(): DocumentSession | null {
    const id = this.#state.activeDoc
    return this.#state.docs.find((d) => d.id === id) ?? null
  }
}

export const store = new Store()

const TOOL_KEYS = [
  'brush',
  'eraser',
  'tone',
  'focus',
  'bucket',
  'gradient',
  'select',
  'wand',
  'objectSel',
  'eyedropper',
  'moveOptions',
  'zoomOut',
  'eraserMode',
  'cropRatio',
  'cropDelete',
  'pencilAutoErase',
  'mixer',
  'eraseToHistory',
  'spot',
  'remove',
] as const

export type ToolKey = (typeof TOOL_KEYS)[number]

export const TOOL_DEFAULTS: Readonly<Pick<AppState, ToolKey>> = Object.fromEntries(TOOL_KEYS.map((k) => [k, store.state[k]])) as Pick<AppState, ToolKey>

const TOOL_GROUPS: Readonly<Record<string, readonly ToolKey[]>> = {
  eraser: ['eraser', 'eraserMode', 'eraseToHistory'],
  pencil: ['brush', 'pencilAutoErase'],
  mixer: ['brush', 'mixer'],
  backgroundEraser: ['eraser'],
  dodge: ['tone'],
  burn: ['tone'],
  sponge: ['tone'],
  blur: ['focus'],
  sharpen: ['focus'],
  smudge: ['focus'],
  bucket: ['bucket'],
  gradient: ['gradient'],
  wand: ['wand', 'select'],
  quickSelection: ['wand', 'select'],
  objectSelection: ['wand', 'select', 'objectSel'],
  eyedropper: ['eyedropper'],
  colorSampler: ['eyedropper'],
  move: ['moveOptions'],
  zoom: ['zoomOut'],
  crop: ['cropRatio', 'cropDelete'],
  spotHealing: ['brush', 'spot'],
  remove: ['brush', 'remove'],
}

export function toolSettingKeys(tool: string): readonly ToolKey[] {
  return TOOL_GROUPS[tool] ?? (/marquee|lasso|polygon|ellipse/i.test(tool) ? ['select'] : ['brush'])
}

export function resetToolSettings(tool: string | null): void {
  const keys = tool === null ? TOOL_KEYS : toolSettingKeys(tool)
  store.set(Object.fromEntries(keys.map((k) => [k, TOOL_DEFAULTS[k]])) as Partial<AppState>)
}

export function useApp<T>(select: (state: AppState) => T): T {
  return useSyncExternalStore(store.subscribe, () => select(store.state))
}

export function useDoc(): DocumentSession | null {
  const docs = useApp((s) => s.docs)
  const active = useApp((s) => s.activeDoc)
  const doc = docs.find((d) => d.id === active) ?? null
  useSyncExternalStore(
    (listener) => (doc ? doc.subscribe(listener) : () => undefined),
    () => doc?.version ?? -1,
  )
  return doc
}

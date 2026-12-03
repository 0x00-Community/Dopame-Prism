import type { AngleControl, DynControl, DynTarget } from '../../paint/dabs.ts'
import type { BlendMode, Rgb } from '../../model/types.ts'
import type { DualModeId } from '../../paint/dualBrush.ts'
import { NO_SYMMETRY, type SymmetrySettings } from '../../paint/symmetry.ts'
import type { ReplaceMode, SpotHealType } from '../../model/ops.ts'

export interface CloneXf {
  readonly scaleX: number
  readonly scaleY: number
  readonly angle: number
  readonly link: boolean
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

export interface ColorReplaceSettings {
  readonly mode: ReplaceMode
  readonly sampling: 'continuous' | 'once' | 'swatch'
  readonly limits: 'contiguous' | 'discontiguous'
  readonly tolerance: number
}

export interface PaintState {
  readonly fg: Rgb
  readonly bg: Rgb
  readonly brush: BrushSettings
  readonly eraser: BrushSettings
  readonly eraserMode: 'brush' | 'pencil'
  readonly eraseToHistory: boolean
  readonly pencilAutoErase: boolean
  readonly mixer: MixerSettings
  readonly symmetry: SymmetrySettings
  readonly tone: { readonly range: 'shadows' | 'midtones' | 'highlights'; readonly exposure: number; readonly sponge: 'saturate' | 'desaturate'; readonly spongeFlow: number }
  readonly focus: { readonly blur: number; readonly sharpen: number; readonly smudge: number; readonly finger: boolean; readonly protect: boolean; readonly sampleAll: boolean }
  readonly bgEraser: { readonly sampling: 'continuous' | 'once'; readonly limits: 'contiguous' | 'discontiguous'; readonly tolerance: number; readonly protect: boolean }
  readonly spot: { readonly type: SpotHealType; readonly sampleAll: boolean }
  readonly remove: { readonly sampleAll: boolean; readonly eachStroke: boolean }
  readonly patternStamp: { readonly patternId: string | null; readonly aligned: boolean }
  readonly colorReplace: ColorReplaceSettings
  readonly redEye: { readonly pupil: number; readonly darken: number }
  readonly patch: { readonly kind: 'normal' | 'content_aware'; readonly mode: 'source' | 'destination'; readonly structure: number; readonly color: number }
  readonly caMove: { readonly mode: 'move' | 'extend'; readonly structure: number; readonly color: number }
  readonly cloneXf: CloneXf
  readonly cloneOverlay: CloneOverlay
  readonly cloneSlot: number
  readonly cloneSlots: readonly (CloneSlotState | null)[]
  readonly cloneAligned: boolean
}

export const PAINT_DEFAULTS: PaintState = {
  fg: [0, 0, 0],
  bg: [255, 255, 255],
  brush: { size: 30, hardness: 0.8, opacity: 1, flow: 1, angle: 0, roundness: 1, spacing: 0.25, ...NO_SCATTER },
  eraser: { size: 50, hardness: 0.5, opacity: 1, flow: 1, angle: 0, roundness: 1, spacing: 0.25, ...NO_SCATTER },
  eraserMode: 'brush',
  eraseToHistory: false,
  pencilAutoErase: false,
  mixer: { wet: 0.1, load: 0.5, mix: 0.5, flow: 1, loadEach: true, sampleAll: false },
  symmetry: NO_SYMMETRY,
  tone: { range: 'midtones', exposure: 0.5, sponge: 'desaturate', spongeFlow: 0.5 },
  focus: { blur: 0.5, sharpen: 0.5, smudge: 0.5, finger: false, protect: true, sampleAll: false },
  bgEraser: { sampling: 'continuous', limits: 'contiguous', tolerance: 128, protect: false },
  spot: { type: 'content_aware', sampleAll: false },
  remove: { sampleAll: false, eachStroke: true },
  patternStamp: { patternId: null, aligned: true },
  colorReplace: { mode: 'color', sampling: 'continuous', limits: 'contiguous', tolerance: 30 },
  redEye: { pupil: 50, darken: 50 },
  patch: { kind: 'normal', mode: 'source', structure: 4, color: 0 },
  caMove: { mode: 'move', structure: 4, color: 0 },
  cloneXf: IDENTITY_CLONE_XF,
  cloneOverlay: { show: true, opacity: 100, clipped: true, autoHide: true, invert: false },
  cloneSlot: 0,
  cloneSlots: [null, null, null, null, null],
  cloneAligned: true,
}

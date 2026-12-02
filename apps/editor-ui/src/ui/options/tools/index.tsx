import { useLayoutEffect, type ComponentType } from 'react'
import type { ToolId } from '../../../state/store.ts'
import { ArtboardOptions } from '../artboardOptions.tsx'
import { MixerOptions } from '../mixerOptions.tsx'
import { RulerOptions } from '../rulerOptions.tsx'
import { ColorSamplerOptions, CountOptions, EyedropperOptions, NoteOptions } from './annotate.tsx'
import { BrushOptions } from './brush.tsx'
import type { ToolOptionsProps } from './common.tsx'
import { CropOptions, PerspectiveCropOptions } from './crop.tsx'
import { BackgroundEraserOptions, MagicEraserOptions } from './eraser.tsx'
import { BucketOptions, GradientOptions } from './fill.tsx'
import { FocusOptions, ToneOptions } from './focus.tsx'
import { MoveOptions } from './move.tsx'
import { PathOptions } from './path.tsx'
import { ContentAwareMoveOptions, PatchOptions, RedEyeOptions, RemoveOptions } from './retouch.tsx'
import { MarqueeOptions, ObjectSelectionOptions, QuickSelectionOptions, WandOptions } from './select.tsx'
import { CustomShapeOptions, ShapeOptions } from './shape.tsx'
import { TypeToolOptions } from './type.tsx'
import { HandOptions, RotateViewOptions, ZoomOptions } from './view.tsx'

function measured(Body: ComponentType): ComponentType<ToolOptionsProps> {
  return function Measured({ onLayout }: ToolOptionsProps) {
    useLayoutEffect(onLayout)
    return <Body />
  }
}

export const Artboard = measured(ArtboardOptions)
export const Mixer = measured(MixerOptions)
export const Ruler = measured(RulerOptions)

export const TOOL_OPTIONS = {
  move: MoveOptions,
  artboard: Artboard,
  marquee: MarqueeOptions,
  ellipse: MarqueeOptions,
  rowMarquee: MarqueeOptions,
  columnMarquee: MarqueeOptions,
  lasso: MarqueeOptions,
  polygon: MarqueeOptions,
  magneticLasso: MarqueeOptions,
  objectSelection: ObjectSelectionOptions,
  quickSelection: QuickSelectionOptions,
  wand: WandOptions,
  crop: CropOptions,
  perspectiveCrop: PerspectiveCropOptions,
  pen: PathOptions,
  freeformPen: PathOptions,
  curvaturePen: PathOptions,
  addAnchor: PathOptions,
  deleteAnchor: PathOptions,
  convertPoint: PathOptions,
  type: TypeToolOptions,
  typeMask: TypeToolOptions,
  verticalType: TypeToolOptions,
  verticalTypeMask: TypeToolOptions,
  pathSelect: PathOptions,
  directSelect: PathOptions,
  rectangle: ShapeOptions,
  roundedRect: ShapeOptions,
  ellipseShape: ShapeOptions,
  triangleShape: ShapeOptions,
  polygonShape: ShapeOptions,
  lineShape: ShapeOptions,
  customShape: CustomShapeOptions,
  eyedropper: EyedropperOptions,
  note: NoteOptions,
  count: CountOptions,
  colorSampler: ColorSamplerOptions,
  ruler: Ruler,
  brush: BrushOptions,
  pencil: BrushOptions,
  colorReplace: BrushOptions,
  mixer: Mixer,
  spotHealing: BrushOptions,
  remove: RemoveOptions,
  healing: BrushOptions,
  patch: PatchOptions,
  contentAwareMove: ContentAwareMoveOptions,
  redEye: RedEyeOptions,
  cloneStamp: BrushOptions,
  patternStamp: BrushOptions,
  historyBrush: BrushOptions,
  dodge: ToneOptions,
  burn: ToneOptions,
  sponge: ToneOptions,
  blur: FocusOptions,
  sharpen: FocusOptions,
  smudge: FocusOptions,
  eraser: BrushOptions,
  backgroundEraser: BackgroundEraserOptions,
  magicEraser: MagicEraserOptions,
  bucket: BucketOptions,
  gradient: GradientOptions,
  hand: HandOptions,
  rotateView: RotateViewOptions,
  zoom: ZoomOptions,
} as const satisfies Record<ToolId, ComponentType<ToolOptionsProps>>

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { ComponentType } from 'react'
import type { ToolId, ToolKey } from '../../state/store.ts'
import { ColorSamplerOptions, CountOptions, EyedropperOptions, NoteOptions } from '../options/tools/annotate.tsx'
import { BrushOptions } from '../options/tools/brush.tsx'
import type { ToolOptionsProps } from '../options/tools/common.tsx'
import { CropOptions, PerspectiveCropOptions } from '../options/tools/crop.tsx'
import { BackgroundEraserOptions, MagicEraserOptions } from '../options/tools/eraser.tsx'
import { BucketOptions, GradientOptions } from '../options/tools/fill.tsx'
import { FocusOptions, ToneOptions } from '../options/tools/focus.tsx'
import { Artboard, Mixer, Ruler } from '../options/tools/measured.tsx'
import { MoveOptions } from '../options/tools/move.tsx'
import { PathOptions } from '../options/tools/path.tsx'
import { ContentAwareMoveOptions, PatchOptions, RedEyeOptions, RemoveOptions } from '../options/tools/retouch.tsx'
import { MarqueeOptions, ObjectSelectionOptions, QuickSelectionOptions, WandOptions } from '../options/tools/select.tsx'
import { CustomShapeOptions, ShapeOptions } from '../options/tools/shape.tsx'
import { TypeToolOptions } from '../options/tools/type.tsx'
import { HandOptions, RotateViewOptions, ZoomOptions } from '../options/tools/view.tsx'
import { TOOL_DESCRIPTORS } from './index.ts'

const SETTINGS: Record<ToolId, readonly ToolKey[]> = {
  move: ['moveOptions'],
  artboard: ['brush'],
  marquee: ['select'],
  ellipse: ['select'],
  rowMarquee: ['select'],
  columnMarquee: ['select'],
  lasso: ['select'],
  polygon: ['select'],
  magneticLasso: ['select'],
  objectSelection: ['wand', 'select', 'objectSel'],
  quickSelection: ['wand', 'select'],
  wand: ['wand', 'select'],
  crop: ['cropRatio', 'cropDelete'],
  perspectiveCrop: ['brush'],
  pen: ['brush'],
  freeformPen: ['brush'],
  curvaturePen: ['brush'],
  addAnchor: ['brush'],
  deleteAnchor: ['brush'],
  convertPoint: ['brush'],
  type: ['brush'],
  typeMask: ['brush'],
  verticalType: ['brush'],
  verticalTypeMask: ['brush'],
  pathSelect: ['brush'],
  directSelect: ['brush'],
  rectangle: ['brush'],
  roundedRect: ['brush'],
  ellipseShape: ['select'],
  triangleShape: ['brush'],
  polygonShape: ['select'],
  lineShape: ['brush'],
  customShape: ['brush'],
  eyedropper: ['eyedropper'],
  note: ['brush'],
  count: ['brush'],
  colorSampler: ['eyedropper'],
  ruler: ['brush'],
  brush: ['brush'],
  pencil: ['brush', 'pencilAutoErase'],
  colorReplace: ['brush'],
  mixer: ['brush', 'mixer'],
  spotHealing: ['brush', 'spot'],
  remove: ['brush', 'remove'],
  healing: ['brush'],
  patch: ['brush'],
  contentAwareMove: ['brush'],
  redEye: ['brush'],
  cloneStamp: ['brush'],
  patternStamp: ['brush'],
  historyBrush: ['brush'],
  dodge: ['tone'],
  burn: ['tone'],
  sponge: ['tone'],
  blur: ['focus'],
  sharpen: ['focus'],
  smudge: ['focus'],
  eraser: ['eraser', 'eraserMode', 'eraseToHistory'],
  backgroundEraser: ['eraser'],
  magicEraser: ['brush'],
  bucket: ['bucket'],
  gradient: ['gradient'],
  hand: ['brush'],
  rotateView: ['brush'],
  zoom: ['zoomOut'],
}

const PRESET_COLOR = new Set<ToolId>(['brush', 'pencil', 'colorReplace', 'bucket', 'gradient', 'rectangle', 'roundedRect', 'ellipseShape', 'triangleShape', 'polygonShape', 'lineShape', 'customShape', 'type', 'verticalType'])

const OPTIONS: Record<ToolId, ComponentType<ToolOptionsProps>> = {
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
}

describe('tool descriptors', () => {
  const entries = Object.entries(TOOL_DESCRIPTORS)

  test('every tool has a descriptor and nothing else does', () => {
    assert.deepEqual(Object.keys(TOOL_DESCRIPTORS).sort(), Object.keys(SETTINGS).sort())
    assert.equal(entries.length, 65)
  })

  test('each descriptor is filed under its own id', () => {
    for (const [key, tool] of entries) assert.equal(tool.id, key)
  })

  test('settings keys are the ones Reset Tool and tool presets used before descriptors', () => {
    for (const [key, tool] of entries) assert.deepEqual(tool.settings, SETTINGS[key as ToolId], key)
  })

  test('the options bar shows the same component per tool as before, shared where it was shared', () => {
    for (const [key, tool] of entries) assert.equal(tool.Options, OPTIONS[key as ToolId], key)
  })

  test('only painting tools offer Include Color in a new tool preset', () => {
    for (const [key, tool] of entries) assert.equal(tool.presetColor, PRESET_COLOR.has(key as ToolId), key)
  })
})

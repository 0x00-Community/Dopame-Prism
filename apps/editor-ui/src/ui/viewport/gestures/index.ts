import * as actions from '../../../actions/index.ts'
import { guideAt, selectGuide } from '../../../actions/guides.ts'
import { isTypeMaskTool, isTypeTool, isVerticalTypeTool, store } from '../../../state/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext, GestureInput } from './context.ts'
import { crop, perspectiveCrop } from './crop.ts'
import { artboardTool } from './artboard.ts'
import { bucket, gradient, magicEraser } from './fill.ts'
import { dragGuide, moveLayers, movePixels } from './move.ts'
import { fieldBlurGesture, irisGesture, pan, puppetGesture, rotateViewGesture, tiltShiftGesture, transformGesture, warpGesture, zoomClick } from './navigate.ts'
import { isBrushTool, paintGuard, stroke } from './paint.ts'
import { curvaturePen, editAnchor, pathSelect, pen } from './paths.ts'
import { backgroundEraser, quickSelection, wand } from './region.ts'
import { adjustPick, colorSampler, eyedropper, ruler, sampleColorRange } from './sample.ts'
import { freeformPen, magneticLasso, marquee, objectSelection, patchTool, polygon, singleLine } from './select.ts'
import { drawCustomShape, drawShape } from './shapes.ts'
import { typeTool } from './text.ts'
import { countGesture, noteGesture } from './annotations.ts'
import { perspectiveWarpGesture } from './perspectiveWarp.ts'
import { sampleBrushGesture } from './contentAwareFill.ts'
import { removeGesture } from './remove.ts'
import { selectMaskStroke } from './selectMask.ts'

export type { GestureInput } from './context.ts'

const MODAL_GESTURES: Partial<Record<actions.ModalId, (ctx: GestureContext) => Gesture | null>> = {
  fieldBlur: (ctx) => fieldBlurGesture(ctx, store.state.fieldBlur!),
  caFill: (ctx) => sampleBrushGesture(ctx),
  perspWarp: (ctx) => perspectiveWarpGesture(ctx, store.state.perspWarp!.mode),
  puppet: (ctx) => puppetGesture(ctx, store.state.puppet!),
  iris: (ctx) => irisGesture(ctx, store.state.iris!),
  tiltShift: (ctx) => tiltShiftGesture(ctx, store.state.tiltShift!),
  warp: (ctx) => warpGesture(ctx, store.state.warp!),
  transform: (ctx) => transformGesture(ctx, store.state.transform!),
}

export function begin(input: GestureInput): Gesture | null {
  const { e, d, canvas } = input
  const tool = store.state.tool
  const eraserEnd = e.pointerType === 'pen' && (e.buttons & 32) !== 0 && (isBrushTool(tool) || tool === 'smudge' || tool === 'dodge' || tool === 'burn' || tool === 'sponge' || tool === 'blur' || tool === 'sharpen')
  const active = input.spaceDown.current ? 'hand' : eraserEnd ? 'eraser' : tool
  const start = toDoc(d, canvas, e)
  const ctx: GestureContext = { ...input, active, start }
  if (store.state.adjustPick) return adjustPick(ctx)
  if (store.state.dialog === 'colorRange' || store.state.dialog === 'replaceColor') return sampleColorRange(ctx)
  if (active === 'hand' || e.button === 1) return pan(ctx)
  const selectMask = store.state.selectMask
  if (selectMask && active !== 'zoom') return selectMaskStroke(ctx, selectMask)
  if (active === 'rotateView') return rotateViewGesture(ctx)
  const modal = actions.firstModal(actions.KEY_ORDER, store.state, (m) => m.id in MODAL_GESTURES)
  if (modal) return MODAL_GESTURES[modal.id]!(ctx)
  if (active === 'zoom') return zoomClick(ctx)
  if (active === 'colorSampler') return colorSampler(ctx)
  if (active === 'ruler') return ruler(ctx)
  if (active === 'note') return noteGesture(ctx)
  if (active === 'count') return countGesture(ctx)
  if (active === 'eyedropper') return eyedropper(ctx)
  if (active === 'pathSelect' || active === 'directSelect') return pathSelect(ctx)
  if (active === 'addAnchor' || active === 'deleteAnchor' || active === 'convertPoint') return editAnchor(ctx)
  if (active === 'pen') return pen(ctx)
  if (active === 'freeformPen') return freeformPen(ctx)
  if (active === 'curvaturePen') return curvaturePen(ctx)
  if (active === 'rowMarquee' || active === 'columnMarquee') return singleLine(ctx, active === 'rowMarquee')
  if (active === 'rectangle' || active === 'roundedRect' || active === 'ellipseShape' || active === 'triangleShape' || active === 'polygonShape' || active === 'lineShape') return drawShape(ctx)
  if (active === 'customShape') return drawCustomShape(ctx)
  if (active === 'marquee' || active === 'ellipse' || active === 'lasso') return marquee(ctx)
  if (active === 'objectSelection') return objectSelection(ctx)
  if (active === 'polygon') return polygon(ctx)
  if (active === 'magneticLasso') return magneticLasso(ctx)
  if (active === 'patch') return patchTool(ctx)
  if (active === 'contentAwareMove') return patchTool(ctx, actions.contentAwareMove)
  if (active === 'redEye') return actions.fixRedEye(start.x, start.y), null
  if (active === 'remove') return removeGesture(ctx)
  if (isTypeTool(active)) return typeTool(ctx, isTypeMaskTool(active), isVerticalTypeTool(active))
  if (active === 'crop') return crop(ctx)
  if (active === 'artboard') return artboardTool(ctx)
  if (active === 'perspectiveCrop') return perspectiveCrop(ctx)
  if (active === 'wand') return wand(ctx)
  if (active === 'backgroundEraser') return backgroundEraser(ctx)
  if (active === 'quickSelection') return quickSelection(ctx)
  if (active === 'bucket') return bucket(ctx)
  if (active === 'magicEraser') return magicEraser(ctx)
  if (active === 'gradient') return gradient(ctx)
  if (active === 'move') {
    const hit = store.state.lockGuides ? null : guideAt(d, start.x, start.y)
    if (hit) return dragGuide(ctx, hit)
  }
  if (store.state.guideSelected) selectGuide(d, null)
  const layerId = d.activeLayerId
  const toning = active === 'dodge' || active === 'burn' || active === 'sponge' || active === 'blur' || active === 'sharpen' || active === 'smudge' || active === 'mixer'
  if (!paintGuard(ctx, toning)) return null
  if (active === 'move' && d.selection) return movePixels(ctx, layerId)
  if (active === 'move') return moveLayers(ctx)
  if (isBrushTool(active) || toning) {
    return stroke(ctx, active, layerId, toning)
  }
  return null
}

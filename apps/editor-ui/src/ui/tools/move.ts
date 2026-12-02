import { guideAt, selectGuide } from '../../actions/index.ts'
import { store } from '../../state/store.ts'
import { Artboard } from '../options/tools/measured.tsx'
import { MoveOptions } from '../options/tools/move.tsx'
import { artboardTool } from '../viewport/gestures/artboard.ts'
import type { GestureContext } from '../viewport/gestures/context.ts'
import { dragGuide, moveLayers, movePixels } from '../viewport/gestures/move.ts'
import { paintGuard } from '../viewport/gestures/paint.ts'
import type { Gesture } from '../viewport/input.ts'
import { tools } from './descriptor.ts'

function move(ctx: GestureContext): Gesture | null {
  const { d, start } = ctx
  const hit = store.state.lockGuides ? null : guideAt(d, start.x, start.y)
  if (hit) return dragGuide(ctx, hit)
  if (store.state.guideSelected) selectGuide(d, null)
  const layerId = d.activeLayerId
  if (!paintGuard(ctx, false)) return null
  if (d.selection) return movePixels(ctx, layerId)
  return moveLayers(ctx)
}

export const MOVE_TOOLS = {
  ...tools(['move'], move, MoveOptions, ['moveOptions']),
  ...tools(['artboard'], artboardTool, Artboard, ['brush']),
}

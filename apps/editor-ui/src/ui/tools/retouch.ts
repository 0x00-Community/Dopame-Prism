import { contentAwareMove, fixRedEye } from '../../actions/index.ts'
import { BrushOptions } from '../options/tools/brush.tsx'
import { ContentAwareMoveOptions, PatchOptions, RedEyeOptions, RemoveOptions } from '../options/tools/retouch.tsx'
import { removeGesture } from '../viewport/gestures/remove.ts'
import { patchTool } from '../viewport/gestures/select.ts'
import { tools } from './descriptor.ts'
import { strokeWith } from './paint.ts'

export const RETOUCH_TOOLS = {
  ...tools(['spotHealing'], strokeWith('spotHealing', false), BrushOptions, ['brush', 'spot']),
  ...tools(['healing'], strokeWith('healing', false), BrushOptions, ['brush']),
  ...tools(['remove'], removeGesture, RemoveOptions, ['brush', 'remove']),
  ...tools(['patch'], (ctx) => patchTool(ctx), PatchOptions, ['brush']),
  ...tools(['contentAwareMove'], (ctx) => patchTool(ctx, contentAwareMove), ContentAwareMoveOptions, ['brush']),
  ...tools(['redEye'], (ctx) => (fixRedEye(ctx.start.x, ctx.start.y), null), RedEyeOptions, ['brush']),
}

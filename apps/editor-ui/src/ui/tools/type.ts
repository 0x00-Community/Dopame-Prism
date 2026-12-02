import { isTypeMaskTool, isVerticalTypeTool } from '../../state/store.ts'
import { TypeToolOptions } from '../options/tools/type.tsx'
import type { GestureContext } from '../viewport/gestures/context.ts'
import { typeTool } from '../viewport/gestures/text.ts'
import { tools } from './descriptor.ts'

const type = (ctx: GestureContext) => typeTool(ctx, isTypeMaskTool(ctx.active), isVerticalTypeTool(ctx.active))

export const TYPE_TOOLS = {
  ...tools(['type', 'verticalType'], type, TypeToolOptions, ['brush'], true),
  ...tools(['typeMask', 'verticalTypeMask'], type, TypeToolOptions, ['brush']),
}

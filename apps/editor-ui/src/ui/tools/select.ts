import { MarqueeOptions, ObjectSelectionOptions, QuickSelectionOptions, WandOptions } from '../options/tools/select.tsx'
import { quickSelection, wand } from '../viewport/gestures/region.ts'
import { magneticLasso, marquee, objectSelection, polygon, singleLine } from '../viewport/gestures/select.ts'
import { tools } from './descriptor.ts'

export const SELECT_TOOLS = {
  ...tools(['marquee', 'ellipse', 'lasso'], marquee, MarqueeOptions, ['select']),
  ...tools(['rowMarquee'], (ctx) => singleLine(ctx, true), MarqueeOptions, ['select']),
  ...tools(['columnMarquee'], (ctx) => singleLine(ctx, false), MarqueeOptions, ['select']),
  ...tools(['polygon'], polygon, MarqueeOptions, ['select']),
  ...tools(['magneticLasso'], magneticLasso, MarqueeOptions, ['select']),
  ...tools(['objectSelection'], objectSelection, ObjectSelectionOptions, ['wand', 'select', 'objectSel']),
  ...tools(['quickSelection'], quickSelection, QuickSelectionOptions, ['wand', 'select']),
  ...tools(['wand'], wand, WandOptions, ['wand', 'select']),
}

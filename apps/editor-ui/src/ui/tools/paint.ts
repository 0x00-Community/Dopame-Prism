import { selectGuide } from '../../actions/index.ts'
import { store } from '../../state/store.ts'
import { BrushOptions } from '../options/tools/brush.tsx'
import { BackgroundEraserOptions } from '../options/tools/eraser.tsx'
import { FocusOptions, ToneOptions } from '../options/tools/focus.tsx'
import { Mixer } from '../options/tools/measured.tsx'
import { paintGuard, stroke, type PaintTool } from '../viewport/gestures/paint.ts'
import { backgroundEraser } from '../viewport/gestures/region.ts'
import { tools, type ToolGesture } from './descriptor.ts'

export function strokeWith(tool: PaintTool, toning: boolean): ToolGesture {
  return (ctx) => {
    const { d } = ctx
    if (store.state.guideSelected) selectGuide(d, null)
    const layerId = d.activeLayerId
    if (!paintGuard(ctx, toning)) return null
    return stroke(ctx, tool, layerId, toning)
  }
}

export const PAINT_TOOLS = {
  ...tools(['brush'], strokeWith('brush', false), BrushOptions, ['brush'], true),
  ...tools(['pencil'], strokeWith('pencil', false), BrushOptions, ['brush', 'pencilAutoErase'], true),
  ...tools(['colorReplace'], strokeWith('colorReplace', false), BrushOptions, ['brush'], true),
  ...tools(['mixer'], strokeWith('mixer', true), Mixer, ['brush', 'mixer']),
  ...tools(['cloneStamp'], strokeWith('cloneStamp', false), BrushOptions, ['brush']),
  ...tools(['patternStamp'], strokeWith('patternStamp', false), BrushOptions, ['brush']),
  ...tools(['historyBrush'], strokeWith('historyBrush', false), BrushOptions, ['brush']),
  ...tools(['eraser'], strokeWith('eraser', false), BrushOptions, ['eraser', 'eraserMode', 'eraseToHistory']),
  ...tools(['backgroundEraser'], backgroundEraser, BackgroundEraserOptions, ['eraser']),
  ...tools(['dodge'], strokeWith('dodge', true), ToneOptions, ['tone']),
  ...tools(['burn'], strokeWith('burn', true), ToneOptions, ['tone']),
  ...tools(['sponge'], strokeWith('sponge', true), ToneOptions, ['tone']),
  ...tools(['blur'], strokeWith('blur', true), FocusOptions, ['focus']),
  ...tools(['sharpen'], strokeWith('sharpen', true), FocusOptions, ['focus']),
  ...tools(['smudge'], strokeWith('smudge', true), FocusOptions, ['focus']),
}

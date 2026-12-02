import { HandOptions, RotateViewOptions, ZoomOptions } from '../options/tools/view.tsx'
import { pan, rotateViewGesture, zoomClick } from '../viewport/gestures/navigate.ts'
import { tools } from './descriptor.ts'

export const VIEW_TOOLS = {
  ...tools(['hand'], pan, HandOptions, ['brush']),
  ...tools(['rotateView'], rotateViewGesture, RotateViewOptions, ['brush']),
  ...tools(['zoom'], zoomClick, ZoomOptions, ['zoomOut']),
}

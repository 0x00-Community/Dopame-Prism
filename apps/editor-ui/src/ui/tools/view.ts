import { HandOptions, RotateViewOptions, ZoomOptions } from '../options/tools/view.tsx'
import { pan, rotateViewGesture, zoomClick } from '../viewport/gestures/navigate.ts'
import { tools } from './descriptor.ts'

export const VIEW_TOOLS = {
  ...tools(['hand'], pan, HandOptions, ['brush'], false, 'beforeSelectMask'),
  ...tools(['rotateView'], rotateViewGesture, RotateViewOptions, ['brush'], false, 'beforeModal'),
  ...tools(['zoom'], zoomClick, ZoomOptions, ['zoomOut']),
}

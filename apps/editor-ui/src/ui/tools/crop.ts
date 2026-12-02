import { CropOptions, PerspectiveCropOptions } from '../options/tools/crop.tsx'
import { crop, perspectiveCrop } from '../viewport/gestures/crop.ts'
import { tools } from './descriptor.ts'

export const CROP_TOOLS = {
  ...tools(['crop'], crop, CropOptions, ['cropRatio', 'cropDelete']),
  ...tools(['perspectiveCrop'], perspectiveCrop, PerspectiveCropOptions, ['brush']),
}

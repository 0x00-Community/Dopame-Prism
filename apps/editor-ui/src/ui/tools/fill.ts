import { BucketOptions, GradientOptions } from '../options/tools/fill.tsx'
import { MagicEraserOptions } from '../options/tools/eraser.tsx'
import { bucket, gradient, magicEraser } from '../viewport/gestures/fill.ts'
import { tools } from './descriptor.ts'

export const FILL_TOOLS = {
  ...tools(['bucket'], bucket, BucketOptions, ['bucket'], true),
  ...tools(['gradient'], gradient, GradientOptions, ['gradient'], true),
  ...tools(['magicEraser'], magicEraser, MagicEraserOptions, ['brush']),
}

import { ColorSamplerOptions, CountOptions, EyedropperOptions, NoteOptions } from '../options/tools/annotate.tsx'
import { Ruler } from '../options/tools/measured.tsx'
import { countGesture, noteGesture } from '../viewport/gestures/annotations.ts'
import { colorSampler, eyedropper, ruler } from '../viewport/gestures/sample.ts'
import { tools } from './descriptor.ts'

export const ANNOTATE_TOOLS = {
  ...tools(['eyedropper'], eyedropper, EyedropperOptions, ['eyedropper']),
  ...tools(['note'], noteGesture, NoteOptions, ['brush']),
  ...tools(['count'], countGesture, CountOptions, ['brush']),
  ...tools(['colorSampler'], colorSampler, ColorSamplerOptions, ['eyedropper']),
  ...tools(['ruler'], ruler, Ruler, ['brush']),
}

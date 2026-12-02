import { fontString, type TextSpec } from '../../paint/text.ts'
import type { RunStyle } from '../../model/textRuns.ts'
import type { TextAlign, TextStyle } from '../../model/types.ts'

export interface TypeSettingsPatch {
  readonly family?: string
  readonly style?: TextStyle
  readonly size?: number
  readonly align?: TextAlign
  readonly leading?: number
  readonly tracking?: number
  readonly justify?: boolean
}

export function textPatch(patch: TypeSettingsPatch, current: { readonly family: string; readonly style: TextStyle }, boxed: boolean): Partial<TextSpec> & RunStyle {
  return {
    ...(patch.family || patch.style ? { font: fontString(patch.family ?? current.family, patch.style ?? current.style) } : {}),
    ...(patch.size ? { size: patch.size, leading: Math.round(patch.size * 1.2) } : {}),
    ...(patch.align ? { align: patch.align } : {}),
    ...(patch.leading !== undefined ? { leading: patch.leading } : {}),
    ...(patch.tracking !== undefined ? { tracking: patch.tracking } : {}),
    ...(patch.justify !== undefined && boxed ? { justify: patch.justify } : {}),
  }
}

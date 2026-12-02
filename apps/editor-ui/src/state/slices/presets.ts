import { BUILT_IN_PATTERNS, type Pattern } from '../../model/patterns.ts'
import type { BrushPreset } from '../presets/brushPresets.ts'
import type { BrushTip } from '../presets/brushTips.ts'
import type { CustomShape } from '../presets/customShapes.ts'
import type { FilterPreview, FilterUi, MacroSelection, MacroSet } from '../../model/types.ts'
import type { GradientDef } from '../../model/gradient.ts'

export interface PresetsState {
  readonly userBrushes: readonly BrushPreset[]
  readonly userShapes: readonly CustomShape[]
  readonly brushTips: readonly BrushTip[]
  readonly gradientPresets: readonly GradientDef[]
  readonly patterns: readonly Pattern[]
  readonly textStylesVersion: number
  readonly activeTextStyle: { readonly character?: string; readonly paragraph?: string }
  readonly macros: readonly MacroSet[]
  readonly macroSelection: MacroSelection | null
  readonly macroRecording: string | null
  readonly macroPlaying: string | null
  readonly lastFilter: { readonly filter: FilterPreview; readonly ui: FilterUi | null } | null
  readonly activeComp: number | null
}

export const PRESETS_DEFAULTS: PresetsState = {
  userBrushes: [],
  userShapes: [],
  brushTips: [],
  gradientPresets: [],
  patterns: BUILT_IN_PATTERNS,
  textStylesVersion: 0,
  activeTextStyle: {},
  macros: [],
  macroSelection: null,
  macroRecording: null,
  macroPlaying: null,
  lastFilter: null,
  activeComp: null,
}

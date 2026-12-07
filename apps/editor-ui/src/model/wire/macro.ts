import type { BlendIfWire, KnockoutWire } from './layer.ts'
import type { LayerStyleSpec } from './style.ts'
import type { AdjustKind, Adjustment, FilterPreview } from './filter.ts'

export type MacroCommand =
  | { readonly kind: 'filter'; readonly filter: FilterPreview }
  | { readonly kind: 'adjust'; readonly adj: Adjustment }
  | { readonly kind: 'autoAdjust'; readonly mode: 'tone' | 'contrast' | 'color' | 'equalize' }
  | { readonly kind: 'adjustmentLayer'; readonly adjKind: AdjustKind }
  | { readonly kind: 'imageSize'; readonly width: number; readonly height: number; readonly resample: 'bicubic' | 'bilinear' | 'nearest' }
  | { readonly kind: 'canvasSize'; readonly width: number; readonly height: number; readonly anchor: readonly [number, number] }
  | { readonly kind: 'rotate'; readonly rotation: 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v' }
  | { readonly kind: 'profile'; readonly mode: 'assign' | 'convert'; readonly profile: string }
  | { readonly kind: 'trim'; readonly basis: 'transparent' | 'topLeft' | 'bottomRight'; readonly sides: { readonly top: boolean; readonly bottom: boolean; readonly left: boolean; readonly right: boolean } }
  | { readonly kind: 'cropToSelection' }
  | { readonly kind: 'fill'; readonly contents: 'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern' | 'content'; readonly opacity: number; readonly patternId?: string }
  | { readonly kind: 'layer'; readonly command: 'new' | 'duplicate' | 'delete' | 'mergeDown' | 'mergeVisible' | 'stampVisible' | 'stampSelected' | 'flatten' }
  | { readonly kind: 'select'; readonly command: 'all' | 'deselect' | 'inverse' }
  | { readonly kind: 'feather'; readonly radius: number }
  | { readonly kind: 'transform'; readonly label: string; readonly matrix: readonly number[] }
  | { readonly kind: 'layerStyle'; readonly style: LayerStyleSpec | null; readonly fill: number; readonly opacity: number; readonly blendIf?: BlendIfWire | null; readonly knockout?: KnockoutWire }
  | { readonly kind: 'adjustmentEdit'; readonly adj: Adjustment }

export interface MacroStep {
  readonly id: string
  readonly label: string
  readonly enabled: boolean
  readonly expanded: boolean
  readonly cmd: MacroCommand
}

export interface Macro {
  readonly id: string
  readonly name: string
  readonly expanded: boolean
  readonly steps: readonly MacroStep[]
}

export interface MacroSet {
  readonly id: string
  readonly name: string
  readonly expanded: boolean
  readonly macros: readonly Macro[]
}

export interface MacroSelection {
  readonly set: string
  readonly macro?: string
  readonly step?: string
}

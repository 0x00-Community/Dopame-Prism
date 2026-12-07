import type { Rgb3, LayerStyleSpec, GradientStops, GradientStyleName } from './style.ts'
import type { AdjustKind } from './filter.ts'
import type { TextSpec } from './text.ts'
import type { Rect, Subpath } from './snapshot.ts'

export type BlendMode =
  | 'normal'
  | 'multiply'
  | 'screen'
  | 'overlay'
  | 'darken'
  | 'lighten'
  | 'color-dodge'
  | 'color-burn'
  | 'hard-light'
  | 'soft-light'
  | 'difference'
  | 'exclusion'
  | 'linear-dodge'
  | 'dissolve'
  | 'linear-burn'
  | 'darker-color'
  | 'lighter-color'
  | 'vivid-light'
  | 'linear-light'
  | 'pin-light'
  | 'hard-mix'
  | 'subtract'
  | 'divide'
  | 'hue'
  | 'saturation'
  | 'color'
  | 'luminosity'

export const BLEND_MODES: readonly { readonly id: BlendMode; readonly label: string; readonly group: number }[] = [
  { id: 'normal', label: 'Normal', group: 0 },
  { id: 'dissolve', label: 'Dissolve', group: 0 },
  { id: 'darken', label: 'Darken', group: 1 },
  { id: 'multiply', label: 'Multiply', group: 1 },
  { id: 'color-burn', label: 'Color Burn', group: 1 },
  { id: 'linear-burn', label: 'Linear Burn', group: 1 },
  { id: 'darker-color', label: 'Darker Color', group: 1 },
  { id: 'lighten', label: 'Lighten', group: 2 },
  { id: 'screen', label: 'Screen', group: 2 },
  { id: 'color-dodge', label: 'Color Dodge', group: 2 },
  { id: 'linear-dodge', label: 'Linear Dodge (Add)', group: 2 },
  { id: 'lighter-color', label: 'Lighter Color', group: 2 },
  { id: 'overlay', label: 'Overlay', group: 3 },
  { id: 'soft-light', label: 'Soft Light', group: 3 },
  { id: 'hard-light', label: 'Hard Light', group: 3 },
  { id: 'vivid-light', label: 'Vivid Light', group: 3 },
  { id: 'linear-light', label: 'Linear Light', group: 3 },
  { id: 'pin-light', label: 'Pin Light', group: 3 },
  { id: 'hard-mix', label: 'Hard Mix', group: 3 },
  { id: 'difference', label: 'Difference', group: 4 },
  { id: 'exclusion', label: 'Exclusion', group: 4 },
  { id: 'subtract', label: 'Subtract', group: 4 },
  { id: 'divide', label: 'Divide', group: 4 },
  { id: 'hue', label: 'Hue', group: 5 },
  { id: 'saturation', label: 'Saturation', group: 5 },
  { id: 'color', label: 'Color', group: 5 },
  { id: 'luminosity', label: 'Luminosity', group: 5 },
]

export const BLEND_INDEX: Readonly<Record<BlendMode, number>> = {
  normal: 0,
  multiply: 1,
  screen: 2,
  overlay: 3,
  darken: 4,
  lighten: 5,
  'color-dodge': 6,
  'color-burn': 7,
  'hard-light': 8,
  'soft-light': 9,
  difference: 10,
  exclusion: 11,
  'linear-dodge': 12,
  dissolve: 13,
  'linear-burn': 14,
  'darker-color': 15,
  'lighter-color': 16,
  'vivid-light': 17,
  'linear-light': 18,
  'pin-light': 19,
  'hard-mix': 20,
  subtract: 21,
  divide: 22,
  hue: 23,
  saturation: 24,
  color: 25,
  luminosity: 26,
}

export const FILL_SPECIAL: ReadonlySet<BlendMode> = new Set<BlendMode>(['color-burn', 'linear-burn', 'color-dodge', 'linear-dodge', 'vivid-light', 'linear-light', 'hard-mix', 'difference'])

export type LayerColor = 'none' | 'red' | 'orange' | 'yellow' | 'green' | 'blue' | 'violet' | 'gray'

export const LAYER_COLORS: readonly { readonly id: LayerColor; readonly label: string; readonly css: string }[] = [
  { id: 'none', label: 'No Color', css: 'transparent' },
  { id: 'red', label: 'Red', css: '#b8443f' },
  { id: 'orange', label: 'Orange', css: '#c0762e' },
  { id: 'yellow', label: 'Yellow', css: '#b6a33a' },
  { id: 'green', label: 'Green', css: '#4f9a4c' },
  { id: 'blue', label: 'Blue', css: '#3f72b8' },
  { id: 'violet', label: 'Violet', css: '#7d5bb4' },
  { id: 'gray', label: 'Gray', css: '#7a7a7a' },
]

export type BlendRangeWire = readonly [number, number, number, number]

export type BlendIfChannel = 'gray' | 'red' | 'green' | 'blue'

export type BlendIfWire = Partial<Record<BlendIfChannel, { readonly this?: BlendRangeWire; readonly under?: BlendRangeWire }>>

export type KnockoutWire = 'none' | 'shallow' | 'deep'

export interface LayerNode {
  readonly id: string
  readonly kind: string
  readonly parent_id: string | null
  readonly name: string
  readonly visible: boolean
  readonly opacity: number
  readonly blend_mode: BlendMode | 'pass-through'
  readonly generation: number
  readonly bounds: Rect
  readonly content_bounds?: Rect
  readonly link?: string
  readonly effects_hidden?: boolean
  readonly color_label?: LayerColor
  readonly outside?: Rect
  readonly mask?: {
    readonly enabled: boolean
    readonly default: number
    readonly generation: number
    readonly stored?: Rect
    readonly density?: number
    readonly feather?: number
    readonly linked?: boolean
  }
  readonly vector_mask?: VectorMaskWire
  readonly display_mask?: {
    readonly enabled: boolean
    readonly default: number
    readonly generation: number
    readonly stored?: Rect
  }
  readonly text?: TextSpec
  readonly fill?: number
  readonly blend_if?: BlendIfWire
  readonly clipped?: boolean
  /** Blending Options › Knockout; absent means none. */
  readonly knockout?: KnockoutWire
  /** Photoshop's Background layer (a PSD's bottom layer without a transparency channel). */
  readonly background?: boolean
  readonly style?: LayerStyleSpec
  readonly shape?: ShapeSpecWire
  readonly fill_layer?: FillLayerWire
  readonly smart?: {
    readonly w: number
    readonly h: number
    readonly matrix: readonly number[]
    readonly version: number
    readonly filters?: readonly SmartFilterWire[]
    readonly mask?: SmartFilterMaskWire
    readonly file?: SmartFileWire
  }
  readonly adjustment?: { readonly kind: AdjustKind; readonly lut?: readonly number[] } & Readonly<Record<string, unknown>>
  readonly locks?: LayerLocks
  readonly artboard?: ArtboardWire
}

export interface SmartFileWire {
  readonly id: string
  readonly name: string
  readonly type: string
  readonly sha256: string
  readonly size: number
  readonly linked?: boolean
}

export type ArtboardBackground = 'white' | 'black' | 'transparent' | 'custom'

export interface ArtboardWire {
  readonly rect: Rect
  readonly background: ArtboardBackground
  readonly color: readonly [number, number, number]
  readonly preset?: string
}

export interface VectorMaskWire {
  readonly enabled: boolean
  readonly linked?: boolean
  readonly invert: boolean
  readonly density: number
  readonly feather: number
  readonly generation: number
  readonly subpaths: readonly Subpath[]
}

export interface SmartFilterMaskWire {
  readonly enabled: boolean
  readonly linked: boolean
  readonly default: number
  readonly generation: number
  readonly stored?: Rect
}

export interface SmartFilterWire {
  readonly args: { readonly kind: string } & Readonly<Record<string, unknown>>
  readonly enabled: boolean
  readonly blend?: BlendMode
  readonly opacity?: number
}

export interface LayerLocks {
  readonly transparent: boolean
  readonly pixels: boolean
  readonly position: boolean
  readonly all: boolean
}

export type LockName = keyof LayerLocks

export type ShapeKind = 'rect' | 'rounded_rect' | 'ellipse' | 'polygon' | 'line' | 'triangle'

export interface ShapeSpecWire {
  readonly kind: ShapeKind
  readonly x: number
  readonly y: number
  readonly w: number
  readonly h: number
  readonly radius?: number
  readonly sides?: number
  readonly star?: number
  readonly weight?: number
  readonly fill: Rgb3 | null
  readonly stroke?: ShapeStrokeWire | null
  readonly angle?: number
}

export interface ShapeStrokeWire {
  readonly width: number
  readonly color: Rgb3
  readonly align: 'inside' | 'center' | 'outside'
  readonly dash?: readonly number[]
  readonly cap?: 'butt' | 'round' | 'square'
  readonly join?: 'miter' | 'round' | 'bevel'
}

export type FillLayerWire =
  | { readonly kind: 'solid'; readonly color: Rgb3 }
  | { readonly kind: 'pattern'; readonly w: number; readonly h: number; readonly scale?: number; readonly binary_index?: number }
  | {
      readonly kind: 'gradient'
      readonly style: GradientStyleName
      readonly angle: number
      readonly scale: number
      readonly reverse: boolean
    } & GradientStops

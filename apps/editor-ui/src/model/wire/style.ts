import type { BlendMode } from './layer.ts'
import type { Rect } from './snapshot.ts'

export type Rgb3 = readonly [number, number, number]

export type ContourPointWire = readonly [number, number] | readonly [number, number, boolean]

export interface ContourWire {
  readonly name: string
  readonly points: readonly ContourPointWire[]
}

export interface ContourFields {
  readonly contour?: ContourWire
  readonly anti_aliased?: boolean
}

export interface NoiseFields extends ContourFields {
  readonly noise?: number
}

export interface GlowFields extends NoiseFields {
  readonly range?: number
  readonly jitter?: number
  readonly fill_type?: 'color' | 'gradient'
  readonly gradient?: GradientStops
}

export type GradientStyleName = 'linear' | 'radial' | 'angle' | 'reflected' | 'diamond'

export type StyleGradient = GradientStops & { readonly style: GradientStyleName; readonly angle: number; readonly scale: number; readonly reverse: boolean }

export interface LayerStyleSpec {
  readonly drop_shadow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly angle: number; readonly distance: number; readonly spread: number; readonly size: number; readonly use_global_light?: boolean } & NoiseFields
  readonly stroke: {
    readonly enabled: boolean
    readonly size: number
    readonly position: 'outside' | 'inside' | 'center'
    readonly color: Rgb3
    readonly opacity: number
    readonly mode: BlendMode
    readonly fill_type?: 'color' | 'gradient' | 'pattern'
    readonly gradient?: StyleGradient
    readonly pattern?: { readonly pattern_id: string; readonly w: number; readonly h: number; readonly scale: number; readonly binary_index?: number }
  }
  readonly color_overlay: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode }
  readonly outer_glow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly spread: number; readonly size: number } & GlowFields
  readonly inner_shadow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly angle: number; readonly distance: number; readonly choke: number; readonly size: number; readonly use_global_light?: boolean } & NoiseFields
  readonly inner_glow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly source: 'edge' | 'center'; readonly choke: number; readonly size: number } & GlowFields
  readonly satin: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly angle: number; readonly distance: number; readonly size: number; readonly invert: boolean } & ContourFields
  readonly bevel_emboss: {
    readonly enabled: boolean
    readonly style: 'inner_bevel' | 'outer_bevel' | 'emboss' | 'pillow_emboss'
    readonly technique?: 'smooth' | 'chisel_hard' | 'chisel_soft'
    readonly depth: number
    readonly direction: 'up' | 'down'
    readonly size: number
    readonly soften: number
    readonly angle: number
    readonly altitude: number
    readonly use_global_light?: boolean
    readonly highlight_color: Rgb3
    readonly highlight_mode: BlendMode
    readonly highlight_opacity: number
    readonly shadow_color: Rgb3
    readonly shadow_mode: BlendMode
    readonly shadow_opacity: number
    readonly gloss_contour?: ContourWire
    readonly gloss_anti_aliased?: boolean
    readonly contour_enabled?: boolean
    readonly contour?: ContourWire
    readonly contour_anti_aliased?: boolean
    readonly texture?: {
      readonly enabled: boolean
      readonly pattern_id: string
      readonly w: number
      readonly h: number
      readonly scale: number
      readonly depth: number
      readonly invert: boolean
      readonly link: boolean
      readonly binary_index?: number
    }
  }
  readonly pattern_overlay: {
    readonly enabled: boolean
    readonly pattern_id: string
    readonly w: number
    readonly h: number
    readonly scale: number
    readonly opacity: number
    readonly mode: BlendMode
    readonly binary_index?: number
  }
  readonly drop_shadow_more?: readonly LayerStyleSpec['drop_shadow'][]
  readonly inner_shadow_more?: readonly LayerStyleSpec['inner_shadow'][]
  readonly stroke_more?: readonly LayerStyleSpec['stroke'][]
  readonly color_overlay_more?: readonly LayerStyleSpec['color_overlay'][]
  readonly gradient_overlay_more?: readonly LayerStyleSpec['gradient_overlay'][]
  readonly gradient_overlay: GradientStops & {
    readonly enabled: boolean
    readonly opacity: number
    readonly mode: BlendMode
    readonly style: GradientStyleName
    readonly angle: number
    readonly scale: number
    readonly reverse: boolean
  }
}

export type Rgb = readonly [number, number, number]

export type Rgba = readonly [number, number, number, number]

export interface StrokeStyle {
  readonly tool: 'brush' | 'eraser' | 'clone' | 'dodge' | 'burn' | 'saturate' | 'desaturate' | 'blur' | 'sharpen' | 'smudge'
  readonly finger?: boolean
  readonly cloneId?: string
  readonly toneRange?: number
  readonly cloneOffset?: readonly [number, number]
  readonly cloneTransform?: readonly [number, number, number, number, number, number]
  readonly color: readonly [number, number, number]
  readonly size: number
  readonly hardness: number
  readonly angle?: number
  readonly roundness?: number
  readonly opacity: number
  readonly flow: number
  readonly clip: Rect | null
  readonly target?: 'pixels' | 'mask'
  readonly lockAlpha?: boolean
  readonly tip?: { readonly w: number; readonly h: number; readonly data: Uint8Array }
  readonly texture?: BrushTextureData
  readonly noise?: boolean
  readonly wet?: boolean
  readonly tipColors?: boolean
  readonly mixerLoad?: number
  readonly paintMode?: number
  readonly protectDetail?: boolean
  readonly sampleAll?: boolean
  readonly dual?: { readonly size: number; readonly hardness: number; readonly mode: number; readonly tip?: { readonly w: number; readonly h: number; readonly data: Uint8Array } }
}

export type GradientInterpolation = 'perceptual' | 'linear' | 'classic'

export interface GradientStops {
  readonly interpolation?: GradientInterpolation
  readonly from: Rgb3
  readonly to: Rgb3
  readonly from_opacity?: number
  readonly to_opacity?: number
  readonly stops?: readonly WireColorStop[]
  readonly opacity_stops?: ReadonlyArray<{ readonly at: number; readonly mid: number; readonly opacity: number }>
}

export interface WireColorStop {
  readonly at: number
  readonly mid: number
  readonly color: Rgb3
}

export interface BrushTextureData {
  readonly w: number
  readonly h: number
  readonly data: Uint8Array
  readonly scale: number
  readonly depth: number
  readonly subtract: boolean
  readonly eachTip: boolean
}

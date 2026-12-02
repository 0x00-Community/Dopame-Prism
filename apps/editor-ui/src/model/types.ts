import type { DuotoneInk } from './duotone.ts'
import type { ColorInfo } from './colorProfile.ts'
import type { CubeLut } from './cube.ts'
import type { EffectChannel } from './layerTree.ts'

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

export interface Rect {
  x: number
  y: number
  w: number
  h: number
}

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
  readonly style?: LayerStyleSpec
  readonly shape?: ShapeSpecWire
  readonly fill_layer?: FillLayerWire
  readonly smart?: {
    readonly w: number
    readonly h: number
    readonly matrix: readonly number[]
    readonly version: number
    readonly filters?: readonly SmartFilterWire[]
  }
  readonly adjustment?: { readonly kind: AdjustKind; readonly lut?: readonly number[] } & Readonly<Record<string, unknown>>
  readonly locks?: LayerLocks
  readonly artboard?: ArtboardWire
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

export interface TiltShift {
  readonly x: number
  readonly y: number
  readonly angle: number
  readonly focus: number
  readonly transition: number
  readonly blur: number
}

export type RawSetting = 'temperature' | 'tint' | 'exposure' | 'contrast' | 'highlights' | 'shadows' | 'whites' | 'blacks' | 'clarity' | 'vibrance' | 'saturation'

export interface BlurPin {
  readonly x: number
  readonly y: number
  readonly blur: number
}

export interface IrisBlur {
  readonly x: number
  readonly y: number
  readonly angle: number
  readonly rx: number
  readonly ry: number
  readonly focus: number
  readonly blur: number
}

export type LensType = 'zoom' | 'prime35' | 'prime105' | 'movie'

export interface ToneRange {
  readonly amount: number
  readonly tone: number
  readonly radius: number
}

export interface FilterUi {
  readonly dialog: string
  readonly slots: readonly unknown[]
}

export interface SmartFilterWire {
  readonly args: { readonly kind: string } & Readonly<Record<string, unknown>>
  readonly enabled: boolean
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
      readonly style: 'linear' | 'radial'
      readonly angle: number
      readonly scale: number
      readonly reverse: boolean
    } & GradientStops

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

export interface DocNote {
  readonly x: number
  readonly y: number
  readonly text: string
  readonly author?: string
  readonly color?: readonly [number, number, number]
}

export interface CountGroup {
  readonly name: string
  readonly color?: readonly [number, number, number]
  readonly visible?: boolean
  readonly points: readonly (readonly [number, number])[]
}

export interface Snapshot {
  readonly schema_version: string
  readonly document_id: string
  readonly name: string
  readonly revision: number
  readonly width: number
  readonly height: number
  readonly working_color_space: string
  readonly color?: ColorInfo
  readonly nodes: readonly LayerNode[]
  readonly selection?: { readonly bounds: Rect; readonly generation: number } | null
  readonly channels?: readonly ChannelInfo[]
  readonly can_reselect?: boolean
  readonly paths?: readonly PathInfo[]
  readonly comps?: readonly LayerComp[]
  readonly global_light?: { readonly angle: number; readonly altitude: number }
  readonly annotations?: { readonly notes?: readonly DocNote[]; readonly counts?: readonly CountGroup[] }
  readonly guides?: Guides
  readonly info?: DocInfo
  readonly color_mode?: 'rgb' | 'gray' | 'indexed' | 'duotone' | 'bitmap'
  readonly duotone?: { readonly inks: readonly DuotoneInk[]; readonly stops: readonly WireColorStop[] } | null
  readonly palette?: readonly (readonly [number, number, number])[]
}

export interface LayerCompState {
  readonly visible: boolean
  readonly opacity: number
  readonly blend: BlendMode | 'pass-through'
  readonly x: number
  readonly y: number
  readonly style: LayerStyleSpec | null
}

export interface LayerComp {
  readonly name: string
  readonly visibility: boolean
  readonly position: boolean
  readonly appearance: boolean
  readonly layers: Readonly<Record<string, LayerCompState>>
}

export type PathAnchor = readonly [number, number, number, number, number, number]
export interface Subpath {
  readonly closed: boolean
  readonly anchors: readonly PathAnchor[]
  readonly op?: 'add' | 'subtract' | 'intersect' | 'exclude'
}
export interface PathInfo {
  readonly id: string
  readonly name: string
  readonly subpaths: readonly Subpath[]
  readonly vector_mask?: string
}

export interface ChannelInfo {
  readonly id: string
  readonly name: string
  readonly default: number
  readonly generation: number
  readonly stored?: Rect
  readonly quick_mask: boolean
  readonly color?: readonly [number, number, number]
  readonly opacity?: number
  readonly selected_areas?: boolean
}

export interface Receipt {
  readonly transaction_id: string
  readonly history_trimmed?: number
  readonly revision: number
  readonly journal_id?: string
  readonly affected: {
    readonly objects: readonly string[]
    readonly created: readonly string[]
    readonly deleted: readonly string[]
    readonly structure: boolean
    readonly rects: readonly ({ layer_id: string; channel?: 'pixels' | 'mask' | 'fill' | EffectChannel } & Rect)[]
    readonly selection?: boolean
    readonly channels?: boolean
    readonly channel_rects?: readonly ({ channel_id: string } & Rect)[]
    readonly paths?: boolean
  }
  readonly snapshot: Snapshot
}

export interface HistoryEntry {
  readonly transaction_id: string
  readonly label: string
  readonly revision: number
  readonly origin: string
}

export type Rgb = readonly [number, number, number]

export type Rgba = readonly [number, number, number, number]

export type ExportFormat = 'png' | 'jpeg' | 'gif' | 'tiff' | 'bmp' | 'psd'

export interface CompatReport {
  readonly preserved: readonly string[]
  readonly degraded: readonly string[]
  readonly lost: readonly string[]
}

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

export type AdjustKind =
  | 'invert'
  | 'desaturate'
  | 'threshold'
  | 'levels'
  | 'hue_saturation'
  | 'curves'
  | 'brightness_contrast'
  | 'posterize'
  | 'exposure'
  | 'vibrance'
  | 'color_balance'
  | 'black_white'
  | 'gradient_map'
  | 'photo_filter'
  | 'channel_mixer'
  | 'selective_color'
  | 'replace_color'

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

export type ToneChannel = 'red' | 'green' | 'blue'

export interface ChannelCurve {
  readonly lut: readonly number[]
  readonly points?: ReadonlyArray<readonly [number, number]>
}

export interface Adjustment {
  readonly kind: AdjustKind
  readonly params: Readonly<Record<string, number>>
  readonly lut?: readonly number[]
  readonly points?: ReadonlyArray<readonly [number, number]>
  readonly curves?: Readonly<Partial<Record<ToneChannel, ChannelCurve>>>
  readonly stops?: readonly WireColorStop[]
}

export type HdrSetting = 'radius' | 'strength' | 'gamma' | 'exposure' | 'detail' | 'shadow' | 'highlight' | 'vibrance' | 'saturation'

export type LensSetting = 'distortion' | 'red_cyan' | 'blue_yellow' | 'vignette' | 'midpoint' | 'scale' | 'angle'

export interface SmartSharpen {
  readonly amount: number
  readonly radius: number
  readonly reduceNoise: number
  readonly remove: 'gaussian' | 'lens' | 'motion'
  readonly angle: number
}

export interface ReduceNoise {
  readonly strength: number
  readonly preserve: number
  readonly color: number
  readonly sharpen: number
}

export type MezzotintType =
  | 'fine_dots'
  | 'medium_dots'
  | 'grainy_dots'
  | 'coarse_dots'
  | 'short_lines'
  | 'medium_lines'
  | 'long_lines'
  | 'short_strokes'
  | 'medium_strokes'
  | 'long_strokes'

export interface SmartBlur {
  readonly threshold: number
  readonly quality: 'low' | 'medium' | 'high'
  readonly mode: 'normal' | 'edge_only' | 'overlay_edge'
}

export interface LensBlur {
  readonly depth: 'none' | 'transparency' | 'mask'
  readonly focal: number
  readonly invert: boolean
  readonly blades: number
  readonly radius: number
  readonly curvature: number
  readonly rotation: number
  readonly brightness: number
  readonly threshold: number
  readonly noise: number
}

export interface RadialBlur {
  readonly amount: number
  readonly method: 'spin' | 'zoom'
  readonly quality: 'draft' | 'good' | 'best'
  readonly x: number
  readonly y: number
}

export interface LightingSpec {
  readonly light: 'spot' | 'point' | 'infinite'
  readonly x: number
  readonly y: number
  readonly angle: number
  readonly radius: number
  readonly intensity: number
  readonly hotspot: number
  readonly color: Rgb
  readonly colorize: Rgb
  readonly exposure: number
  readonly gloss: number
  readonly metallic: number
  readonly ambience: number
  readonly texture: 'none' | 'red' | 'green' | 'blue' | 'transparency'
  readonly height: number
}

export interface DisplaceSpec {
  readonly horizontal: number
  readonly vertical: number
  readonly map: 'stretch' | 'tile'
  readonly undefined: 'wrap' | 'repeat'
  readonly mapId: string
}

export interface ExtrudeSpec {
  readonly type: 'blocks' | 'pyramids'
  readonly size: number
  readonly depth: number
  readonly depthMode: 'random' | 'level'
  readonly solid: boolean
  readonly maskIncomplete: boolean
}

export interface FilterPreview {
  readonly kind: 'gaussian_blur' | 'unsharp_mask' | 'add_noise' | 'box_blur' | 'motion_blur' | 'high_pass' | 'minimum' | 'maximum' | 'emboss' | 'find_edges' | 'twirl' | 'pinch' | 'spherize' | 'polar' | 'ripple' | 'clouds' | 'difference_clouds' | 'mosaic' | 'solarize' | 'wave' | 'zigzag' | 'crystallize' | 'pointillize' | 'blur' | 'blur_more' | 'sharpen' | 'sharpen_more' | 'average' | 'median' | 'diffuse' | 'wind' | 'offset' | 'dust_scratches' | 'trace_contour' | 'tiles' | 'custom' | 'fibers' | 'despeckle' | 'hsb_hsl' | 'warp' | 'surface_blur' | 'shadows_highlights' | 'lens_flare' | 'tilt_shift' | 'iris_blur' | 'field' | 'field_blur' | 'camera_raw' | 'smart_sharpen' | 'reduce_noise' | 'color_halftone' | 'oil_paint' | 'hdr_toning' | 'lens_correction' | 'cutout' | 'poster_edges' | 'glowing_edges' | 'photocopy' | 'grain' | 'ink_outlines' | 'radial_blur' | 'facet' | 'fragment' | 'mezzotint' | 'smart_blur' | 'glass' | 'ocean_ripple' | 'diffuse_glow' | 'color_lookup' | 'stamp' | 'torn_edges' | 'reticulation' | 'note_paper' | 'film_grain' | 'dry_brush' | 'plastic_wrap' | 'watercolor'
    | 'accented_edges' | 'dark_strokes' | 'spatter' | 'crosshatch' | 'stained_glass' | 'craquelure' | 'mosaic_tiles' | 'patchwork'
    | 'charcoal' | 'chalk_charcoal' | 'bas_relief' | 'chrome' | 'paint_daubs' | 'palette_knife' | 'sponge' | 'neon_glow'
    | 'graphic_pen' | 'halftone_pattern' | 'plaster' | 'water_paper'
    | 'conte_crayon' | 'angled_strokes' | 'sprayed_strokes' | 'sumi_e'
    | 'colored_pencil' | 'fresco' | 'rough_pastels' | 'smudge_stick' | 'underpainting' | 'texturizer' | 'lens_blur'
    | 'sharpen_edges' | 'de_interlace' | 'ntsc_colors' | 'shear' | 'lighting_effects' | 'displace' | 'shape_blur' | 'extrude' | 'tree' | 'picture_frame' | 'flame'
  readonly radius: number
  readonly lighting?: LightingSpec
  readonly tree?: TreeSpec
  readonly frame?: FrameSpec
  readonly flame?: FlameSpec & { readonly subpaths: readonly Subpath[] }
  readonly deinterlace?: { readonly eliminate: 'odd' | 'even'; readonly create: 'duplication' | 'interpolation' }
  readonly shear?: { readonly points: readonly (readonly [number, number])[]; readonly undefined: 'wrap' | 'repeat' }
  readonly displace?: DisplaceSpec
  readonly shapeKernel?: readonly Subpath[]
  readonly extrude?: ExtrudeSpec
  readonly smartBlur?: SmartBlur
  readonly lut?: CubeLut
  readonly radial?: RadialBlur
  readonly lensBlur?: LensBlur
  readonly mezzotint?: MezzotintType
  readonly raw?: Readonly<Partial<Record<RawSetting, number>>>
  readonly smart?: SmartSharpen
  readonly denoise?: ReduceNoise
  readonly screen?: readonly [number, number, number]
  readonly hdr?: Readonly<Record<HdrSetting, number>>
  readonly lens?: Readonly<Record<LensSetting, number>>
  readonly art?: readonly [number, number, number]
  readonly oil?: { readonly stylization: number; readonly cleanliness: number; readonly shine: number; readonly angle: number }
  readonly blurPins?: readonly BlurPin[]
  readonly field?: { readonly gw: number; readonly gh: number; readonly d: Float32Array }
  readonly tilt?: TiltShift
  readonly iris?: IrisBlur
  readonly flare?: { readonly x: number; readonly y: number; readonly brightness: number; readonly lens: LensType }
  readonly shadows?: ToneRange
  readonly highlights?: ToneRange
  readonly points?: readonly number[]
  readonly whole?: boolean
  readonly hsMode?: 'hsb' | 'hsl'
  readonly variance?: number
  readonly strength?: number
  readonly kernel?: readonly number[]
  readonly scale?: number
  readonly offset?: number
  readonly tileCount?: number
  readonly maxOffset?: number
  readonly edge?: 'lower' | 'upper'
  readonly offsetX?: number
  readonly offsetY?: number
  readonly undefinedAreas?: 'transparent' | 'repeat' | 'wrap'
  readonly windMethod?: 'wind' | 'blast'
  readonly windFrom?: 'left' | 'right'
  readonly amplitude?: number
  readonly waveType?: 'sine' | 'triangle' | 'square'
  readonly ridges?: number
  readonly zigStyle?: 'around_center' | 'out_from_center' | 'pond_ripples'
  readonly cell?: number
  readonly foreground?: Rgb
  readonly background?: Rgb
  readonly mode?: 'rect_to_polar' | 'polar_to_rect'
  readonly wavelength?: number
  readonly box?: Rect
  readonly canvas?: { readonly w: number; readonly h: number }
  readonly height?: number
  readonly amount?: number
  readonly threshold?: number
  readonly distribution?: 'uniform' | 'gaussian'
  readonly monochromatic?: boolean
  readonly seed?: number
  readonly angle?: number
  readonly distance?: number
}

export interface JournalEntry {
  readonly journal_id: string
  readonly name: string
  readonly revision: number
  readonly width: number
  readonly height: number
  readonly time_ms: number
  readonly bytes: number
  readonly recoverable: boolean
}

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
  | { readonly kind: 'layerStyle'; readonly style: LayerStyleSpec | null; readonly fill: number; readonly opacity: number; readonly blendIf?: BlendIfWire | null }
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

export interface Guides {
  readonly h: readonly number[]
  readonly v: readonly number[]
}

export type TextAlign = 'left' | 'center' | 'right'
export type TextStyle = 'Regular' | 'Bold' | 'Italic' | 'Bold Italic'

export interface TreeSpec {
  readonly tree: 'oak' | 'maple' | 'birch' | 'pine' | 'cherry' | 'bare'
  readonly seed: number
  readonly light: number
  readonly leaves: number
  readonly leaf_size: number
  readonly height: number
  readonly thickness: number
}

export interface DocInfo {
  readonly title?: string
  readonly author?: string
  readonly description?: string
  readonly keywords?: readonly string[]
  readonly copyright_status?: 'copyrighted' | 'public'
  readonly copyright_notice?: string
  readonly copyright_url?: string
}

export interface FlameSpec {
  readonly style: 'along' | 'multiple' | 'directed' | 'candle'
  readonly seed: number
  readonly length: number
  readonly width: number
  readonly interval: number
  readonly turbulence: number
  readonly angle: number
  readonly color?: Rgb3
}

export interface FrameSpec {
  readonly style: 'bevel' | 'vine' | 'flowers' | 'dots'
  readonly seed: number
  readonly margin: number
  readonly size: number
  readonly density: number
  readonly color: Rgb3
  readonly accent: Rgb3
}

export type TextAntialias = 'sharp' | 'crisp' | 'strong' | 'smooth'

export interface TextRun {
  readonly length: number
  readonly font?: string
  readonly size?: number
  readonly color?: Rgb
  readonly tracking?: number
  readonly baseline_shift?: number
  readonly faux_bold?: boolean
  readonly faux_italic?: boolean
  readonly underline?: boolean
  readonly strike?: boolean
  readonly upright_roman?: boolean
  readonly tcy?: boolean
}

export interface TextSpec {
  readonly content: string
  readonly font: string
  readonly size: number
  readonly color: Rgb
  readonly x: number
  readonly y: number
  readonly align: TextAlign
  readonly leading: number
  readonly antialias: boolean
  readonly aa?: TextAntialias
  readonly box?: { readonly w: number; readonly h: number }
  readonly tracking?: number
  readonly justify?: boolean
  readonly warp?: import('./geometry/warpStyles.ts').TextWarp
  readonly vertical?: boolean
  readonly runs?: readonly TextRun[]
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

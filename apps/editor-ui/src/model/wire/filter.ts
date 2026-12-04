import type { CubeLut } from '../cube.ts'
import type { Rgb3, Rgb, WireColorStop } from './style.ts'
import type { Rect, Subpath } from './snapshot.ts'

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
  readonly group?: number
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

export type GalleryValues = Readonly<Record<string, number>>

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
  readonly art?: GalleryValues
  readonly oil?: { readonly stylization: number; readonly cleanliness: number; readonly shine: number; readonly angle: number }
  readonly blurPins?: readonly BlurPin[]
  readonly field?: { readonly gw: number; readonly gh: number; readonly d: Float32Array }
  readonly tilt?: TiltShift
  readonly iris?: IrisBlur
  readonly flare?: { readonly x: number; readonly y: number; readonly brightness: number; readonly lens: LensType }
  readonly shadows?: ToneRange
  readonly highlights?: ToneRange
  readonly points?: readonly number[]
  readonly grid?: { readonly cols: number; readonly rows: number; readonly us: readonly number[]; readonly vs: readonly number[] }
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

export interface TreeSpec {
  readonly tree: 'oak' | 'maple' | 'birch' | 'pine' | 'cherry' | 'bare'
  readonly seed: number
  readonly light: number
  readonly leaves: number
  readonly leaf_size: number
  readonly height: number
  readonly thickness: number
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

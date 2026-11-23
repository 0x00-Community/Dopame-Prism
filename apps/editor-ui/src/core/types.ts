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

export const BLEND_MODES: readonly { readonly id: BlendMode; readonly label: string; readonly group: number }[] = [
  { id: 'normal', label: 'Normal', group: 0 },
  { id: 'darken', label: 'Darken', group: 1 },
  { id: 'multiply', label: 'Multiply', group: 1 },
  { id: 'color-burn', label: 'Color Burn', group: 1 },
  { id: 'lighten', label: 'Lighten', group: 2 },
  { id: 'screen', label: 'Screen', group: 2 },
  { id: 'color-dodge', label: 'Color Dodge', group: 2 },
  { id: 'linear-dodge', label: 'Linear Dodge (Add)', group: 2 },
  { id: 'overlay', label: 'Overlay', group: 3 },
  { id: 'soft-light', label: 'Soft Light', group: 3 },
  { id: 'hard-light', label: 'Hard Light', group: 3 },
  { id: 'difference', label: 'Difference', group: 4 },
  { id: 'exclusion', label: 'Exclusion', group: 4 },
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
}

export interface Rect {
  x: number
  y: number
  w: number
  h: number
}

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
  // `stored`: where the worker keeps values; elsewhere the mask is `default` (protocol §3)
  readonly mask?: { readonly enabled: boolean; readonly default: number; readonly generation: number; readonly stored?: Rect }
  readonly text?: TextSpec
  readonly fill?: number
  // clipped to the layer below (Layer > Create Clipping Mask, protocol §6.3)
  readonly clipped?: boolean
  readonly style?: LayerStyleSpec
  readonly shape?: ShapeSpecWire
  // kind "fill": Layer > New Fill Layer (protocol §5.17)
  readonly fill_layer?: FillLayerWire
  // kind "adjustment": the adjustment on the wire, `{kind, ...params, lut?}` (protocol §5.7)
  readonly adjustment?: { readonly kind: AdjustKind; readonly lut?: readonly number[] } & Readonly<Record<string, unknown>>
  readonly locks?: LayerLocks
}

// Photoshop's four lock buttons (protocol §5.14).
export interface LayerLocks {
  readonly transparent: boolean
  readonly pixels: boolean
  readonly position: boolean
  readonly all: boolean
}
export type LockName = keyof LayerLocks

// Shape layer geometry on the wire (protocol §5.13), document pixels.
export type ShapeKind = 'rect' | 'rounded_rect' | 'ellipse'
export interface ShapeSpecWire {
  readonly kind: ShapeKind
  readonly x: number
  readonly y: number
  readonly w: number
  readonly h: number
  readonly radius?: number
  readonly fill: Rgb3
}

// A fill layer's spec on the wire (protocol §5.17).
export type FillLayerWire =
  | { readonly kind: 'solid'; readonly color: Rgb3 }
  | { readonly kind: 'gradient'; readonly from: Rgb3; readonly to: Rgb3; readonly style: 'linear' | 'radial'; readonly angle: number; readonly scale: number; readonly reverse: boolean }

// Layer style on the wire (protocol §5.12).
export type Rgb3 = readonly [number, number, number]
export interface LayerStyleSpec {
  readonly drop_shadow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly angle: number; readonly distance: number; readonly spread: number; readonly size: number }
  readonly stroke: { readonly enabled: boolean; readonly size: number; readonly position: 'outside' | 'inside' | 'center'; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode }
  readonly color_overlay: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode }
  readonly outer_glow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly spread: number; readonly size: number }
  readonly inner_shadow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly angle: number; readonly distance: number; readonly choke: number; readonly size: number }
  readonly inner_glow: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly source: 'edge' | 'center'; readonly choke: number; readonly size: number }
  readonly satin: { readonly enabled: boolean; readonly color: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly angle: number; readonly distance: number; readonly size: number; readonly invert: boolean }
  readonly bevel_emboss: {
    readonly enabled: boolean
    readonly style: 'inner_bevel' | 'outer_bevel' | 'emboss' | 'pillow_emboss'
    readonly depth: number
    readonly direction: 'up' | 'down'
    readonly size: number
    readonly soften: number
    readonly angle: number
    readonly altitude: number
    readonly highlight_color: Rgb3
    readonly highlight_mode: BlendMode
    readonly highlight_opacity: number
    readonly shadow_color: Rgb3
    readonly shadow_mode: BlendMode
    readonly shadow_opacity: number
  }
  readonly gradient_overlay: { readonly enabled: boolean; readonly from: Rgb3; readonly to: Rgb3; readonly opacity: number; readonly mode: BlendMode; readonly style: 'linear' | 'radial'; readonly angle: number; readonly scale: number; readonly reverse: boolean }
}

export interface Snapshot {
  readonly schema_version: string
  readonly document_id: string
  readonly name: string
  readonly revision: number
  readonly width: number
  readonly height: number
  readonly working_color_space: string
  readonly nodes: readonly LayerNode[]
  readonly selection?: { readonly bounds: Rect; readonly generation: number } | null
  readonly channels?: readonly ChannelInfo[]
  readonly can_reselect?: boolean
  readonly paths?: readonly PathInfo[]
}

// A vector path (protocol §5.16): anchors [x, y, in_x, in_y, out_x, out_y].
export type PathAnchor = readonly [number, number, number, number, number, number]
export interface Subpath {
  readonly closed: boolean
  readonly anchors: readonly PathAnchor[]
}
export interface PathInfo {
  readonly id: string
  readonly name: string
  readonly subpaths: readonly Subpath[]
}

// An alpha channel (protocol §5.15); the Quick Mask is the one with `quick_mask`.
export interface ChannelInfo {
  readonly id: string
  readonly name: string
  readonly default: number
  readonly generation: number
  readonly stored?: Rect
  readonly quick_mask: boolean
}

export interface Receipt {
  readonly transaction_id: string
  readonly revision: number
  readonly journal_id?: string
  readonly affected: {
    readonly objects: readonly string[]
    readonly created: readonly string[]
    readonly deleted: readonly string[]
    readonly structure: boolean
    readonly rects: readonly ({ layer_id: string; channel?: 'pixels' | 'mask' | 'shadow' | 'stroke' | 'fill' | 'glow' | 'inner' | 'inner_glow' | 'satin' | 'bevel_highlight' | 'bevel_shadow' } & Rect)[]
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

export type ExportFormat = 'png' | 'jpeg' | 'psd'

export interface CompatReport {
  readonly preserved: readonly string[]
  readonly degraded: readonly string[]
  readonly lost: readonly string[]
}

export interface StrokeStyle {
  readonly tool: 'brush' | 'eraser' | 'clone' | 'dodge' | 'burn' | 'saturate' | 'desaturate' | 'blur' | 'sharpen' | 'smudge'
  // Smudge: Finger Painting starts with `color`
  readonly finger?: boolean
  // Clone / History Brush: the display layer the source pixels come from (default the layer itself)
  readonly cloneId?: string
  // Dodge / Burn: 0 shadows, 1 midtones, 2 highlights
  readonly toneRange?: number
  // Clone Stamp: painted pixel (x, y) copies the layer at (x - dx, y - dy)
  readonly cloneOffset?: readonly [number, number]
  readonly color: readonly [number, number, number]
  readonly size: number
  readonly hardness: number
  // Brush tip Angle (degrees) and Roundness (0..1]
  readonly angle?: number
  readonly roundness?: number
  readonly opacity: number
  readonly flow: number
  readonly clip: Rect | null
  readonly target?: 'pixels' | 'mask'
  // the layer's transparent pixels are locked: paint keeps each pixel's alpha (protocol §5.14)
  readonly lockAlpha?: boolean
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

export interface Adjustment {
  readonly kind: AdjustKind
  readonly params: Readonly<Record<string, number>>
  readonly lut?: readonly number[]
  readonly points?: ReadonlyArray<readonly [number, number]>  // curves: control points behind `lut`
}

export interface FilterPreview {
  readonly kind: 'gaussian_blur' | 'unsharp_mask' | 'add_noise' | 'box_blur' | 'motion_blur' | 'high_pass' | 'minimum' | 'maximum' | 'emboss' | 'find_edges' | 'twirl' | 'pinch' | 'spherize' | 'polar' | 'ripple' | 'clouds' | 'difference_clouds' | 'mosaic' | 'solarize' | 'wave' | 'zigzag' | 'crystallize' | 'pointillize' | 'blur' | 'blur_more' | 'sharpen' | 'sharpen_more' | 'average' | 'median' | 'diffuse' | 'wind' | 'offset' | 'dust_scratches' | 'trace_contour' | 'tiles' | 'custom' | 'fibers' | 'despeckle' | 'hsb_hsl'
  readonly radius: number
  // HSB/HSL: the row order written into R, G, B
  readonly hsMode?: 'hsb' | 'hsl'
  // Fibers: Variance and Strength (1..64)
  readonly variance?: number
  readonly strength?: number
  // Custom: a 5x5 kernel (row-major), Scale and Offset
  readonly kernel?: readonly number[]
  readonly scale?: number
  readonly offset?: number
  // Tiles: Number of Tiles (across the shorter side) and Maximum Offset (%)
  readonly tileCount?: number
  readonly maxOffset?: number
  // Trace Contour: which side of the level is outlined (threshold is the level)
  readonly edge?: 'lower' | 'upper'
  // Offset: the shift and what fills the uncovered area
  readonly offsetX?: number
  readonly offsetY?: number
  readonly undefinedAreas?: 'transparent' | 'repeat' | 'wrap'
  // Wind: Wind (8 px) or Blast (24 px) streaks, blowing from the left or the right
  readonly windMethod?: 'wind' | 'blast'
  readonly windFrom?: 'left' | 'right'
  // Wave: amplitude (px) and type; ZigZag: ridges and style (amount is its Amount)
  readonly amplitude?: number
  readonly waveType?: 'sine' | 'triangle' | 'square'
  readonly ridges?: number
  readonly zigStyle?: 'around_center' | 'out_from_center' | 'pond_ripples'
  // Mosaic: the cell size in pixels
  readonly cell?: number
  // Clouds / Difference Clouds: between the background (0) and foreground (1) colours
  readonly foreground?: Rgb
  readonly background?: Rgb
  // Distort: Polar Coordinates' direction; Ripple's wavelength in pixels (Size)
  readonly mode?: 'rect_to_polar' | 'polar_to_rect'
  readonly wavelength?: number
  // set by the page for the preview: the effect's box and the canvas size
  readonly box?: Rect
  readonly canvas?: { readonly w: number; readonly h: number }
  // Emboss: Height (with angle and amount)
  readonly height?: number
  readonly amount?: number
  readonly threshold?: number
  // Add Noise (protocol §5.11)
  readonly distribution?: 'uniform' | 'gaussian'
  readonly monochromatic?: boolean
  readonly seed?: number
  // Motion Blur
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

// Window > Actions (Photoshop's Actions panel). A recorded command with its settings;
// playback calls the same command (core/macros.ts). "Macro" in code, so the names do
// not collide with core/actions.ts.
export type MacroCommand =
  | { readonly kind: 'filter'; readonly filter: FilterPreview }
  | { readonly kind: 'adjust'; readonly adj: Adjustment }
  | { readonly kind: 'autoAdjust'; readonly mode: 'tone' | 'contrast' | 'color' | 'equalize' }
  | { readonly kind: 'adjustmentLayer'; readonly adjKind: AdjustKind }
  | { readonly kind: 'imageSize'; readonly width: number; readonly height: number; readonly resample: 'bicubic' | 'bilinear' | 'nearest' }
  | { readonly kind: 'canvasSize'; readonly width: number; readonly height: number; readonly anchor: readonly [number, number] }
  | { readonly kind: 'rotate'; readonly rotation: 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v' }
  | { readonly kind: 'trim'; readonly basis: 'transparent' | 'topLeft' | 'bottomRight'; readonly sides: { readonly top: boolean; readonly bottom: boolean; readonly left: boolean; readonly right: boolean } }
  | { readonly kind: 'cropToSelection' }
  | { readonly kind: 'fill'; readonly contents: 'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern'; readonly opacity: number; readonly patternId?: string }
  | { readonly kind: 'layer'; readonly command: 'new' | 'duplicate' | 'delete' | 'mergeDown' | 'mergeVisible' | 'flatten' }
  | { readonly kind: 'select'; readonly command: 'all' | 'deselect' | 'inverse' }
  | { readonly kind: 'feather'; readonly radius: number }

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

// What the Actions panel has selected: a set, an action in it, or one of its steps.
export interface MacroSelection {
  readonly set: string
  readonly macro?: string
  readonly step?: string
}

// Guides (View > Show > Guides): horizontal ones at document y, vertical ones at
// document x, kept per open document in the page (not saved or recovered in v1).
export interface Guides {
  readonly h: readonly number[]
  readonly v: readonly number[]
}

export type TextAlign = 'left' | 'center' | 'right'
export type TextStyle = 'Regular' | 'Bold' | 'Italic' | 'Bold Italic'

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
}

import type { DuotoneInk } from './duotone.ts'
import type { TextSpec } from './types.ts'
import type { GradientWire } from './gradient.ts'
import type {
  ArtboardBackground,
  FillLayerWire,
  AdjustKind,
  BlendIfWire,
  BlendMode,
  LayerLocks,
  LayerStyleSpec,
  Rect,
  Rgba,
  ShapeSpecWire,
  Subpath,
  LensType,
  LightingSpec,
  TreeSpec,
  DocInfo,
  LayerColor,
  FrameSpec,
  FlameSpec,
  LayerComp,
  RawSetting,
  HdrSetting,
  LensSetting,
  MezzotintType,
  LensBlur,
} from './types.ts'

export type ReplaceMode = 'hue' | 'saturation' | 'color' | 'luminosity'

type Channel = { readonly channel?: 'pixels' | 'mask' | 'alpha'; readonly channel_id?: string }
type Empty = Readonly<Record<string, never>>
type SketchColors = { readonly foreground: readonly [number, number, number]; readonly background: readonly [number, number, number] }
type SelectionMode = 'replace' | 'add' | 'subtract' | 'intersect'
type Resample = 'nearest' | 'bilinear' | 'bicubic'
export type ChannelOptionsWire = { readonly color?: readonly [number, number, number]; readonly opacity?: number; readonly selected_areas?: boolean }
export type CalcBlend = BlendMode | 'add' | 'subtract'
export type ChannelSourceWire = { readonly source_id: string; readonly channel: string; readonly invert: boolean }

export type SelectionShape =
  | { readonly kind: 'rect' | 'ellipse'; readonly x: number; readonly y: number; readonly w: number; readonly h: number }
  | { readonly kind: 'polygon'; readonly points: readonly number[] }
  | { readonly kind: 'all' }

export interface OpArgs {
  'layer.create': { readonly name: string; readonly index?: number; readonly fill?: Rgba }
  'layer.delete': Empty
  'layer.duplicate': { readonly name?: string }
  'layer.color.set': { readonly color: LayerColor }
  'layer.rename': { readonly name: string }
  'layer.opacity.set': { readonly opacity: number }
  'layer.visibility.set': { readonly visible: boolean }
  'layer.blend.set': { readonly mode: BlendMode | 'pass-through' }
  'layer.reorder': { readonly index: number }
  'layer.translate': { readonly dx: number; readonly dy: number; readonly part?: 'layer' | 'mask' | 'vector_mask' }
  'layer.merge_down': { readonly keep?: boolean }
  'layer.merge': { readonly with?: readonly string[]; readonly background?: readonly [number, number, number]; readonly name?: string }
  'layer.stamp': { readonly with?: readonly string[]; readonly name?: string }
  'layer.move': { readonly parent: string | null; readonly index: number }
  'layer.group': { readonly name?: string; readonly empty?: boolean; readonly with?: readonly string[] }
  'layer.ungroup': Empty
  'artboard.create': {
    readonly rect?: Rect
    readonly background?: ArtboardBackground
    readonly color?: readonly [number, number, number]
    readonly preset?: string
    readonly name?: string
    readonly layers?: readonly string[]
    readonly group?: string
  }
  'artboard.set': { readonly rect?: Rect; readonly background?: ArtboardBackground; readonly color?: readonly [number, number, number]; readonly preset?: string }
  'layer.style.set': { readonly style: LayerStyleSpec | null }
  'shape.create': { readonly shape: ShapeSpecWire; readonly name?: string; readonly index?: number }
  'shape.update': { readonly shape: ShapeSpecWire }
  'fill_layer.create': { readonly fill: FillLayerWire; readonly name?: string; readonly index?: number; readonly vector_mask?: { readonly subpaths: readonly Subpath[] } }
  'fill_layer.update': { readonly fill: FillLayerWire }
  'image.mode': {
    readonly depth?: 8 | 16
    readonly color?: 'rgb' | 'gray' | 'indexed' | 'duotone' | 'bitmap'
    readonly method?: 'threshold' | 'pattern' | 'diffusion' | 'halftone'
    readonly frequency?: number
    readonly angle?: number
    readonly shape?: 'round' | 'ellipse' | 'line' | 'square' | 'cross' | 'diamond'
    readonly palette?: string
    readonly colors?: number
    readonly dither?: 'none' | 'diffusion'
    readonly inks?: readonly DuotoneInk[]
  }
  'image.rotate':
    | { readonly rotation: 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v' }
    | { readonly rotation: 'arbitrary'; readonly angle: number; readonly fill?: Rgba }
  'fill.content_aware': { readonly seed: number; readonly patch?: number; readonly context?: number; readonly sample?: { readonly binary_index: number }; readonly output?: 'current' | 'new_layer' }
  'patch.apply': { readonly dx: number; readonly dy: number; readonly mode: 'source' | 'destination' }
  'stroke.remove': { readonly strokes: readonly RemoveStroke[]; readonly sample_all?: boolean; readonly seed?: number }
  'layer.matting': { readonly mode: 'defringe' | 'remove_black' | 'remove_white'; readonly width?: number }
  'image.apply': {
    readonly source_id: string
    readonly channel: string
    readonly invert: boolean
    readonly mode: CalcBlend
    readonly opacity: number
    readonly scale?: number
    readonly offset?: number
    readonly mask?: ChannelSourceWire
  }
  'image.calculations': {
    readonly source1: ChannelSourceWire
    readonly source2: ChannelSourceWire
    readonly mode: CalcBlend
    readonly opacity: number
    readonly scale?: number
    readonly offset?: number
    readonly mask?: ChannelSourceWire
    readonly result: 'channel' | 'selection'
    readonly name?: string
  }
  'adjust.match_color': {
    readonly source_id: string
    readonly luminance: number
    readonly intensity: number
    readonly fade: number
    readonly neutralize: boolean
  }
  'red_eye.apply': { readonly x: number; readonly y: number; readonly pupil: number; readonly darken: number }
  'image.assign_profile': { readonly profile: string }
  'image.convert_profile': { readonly profile: string }
  'layer.via_copy': { readonly cut?: boolean; readonly fill?: Rgba; readonly name?: string }
  'pixels.paste': { readonly rect: Rect; readonly name?: string; readonly index?: number; readonly mask?: 'selection' | 'selection_inverse' }
  'layer.fill.set': { readonly fill: number }
  'layer.blend_if.set': { readonly blend_if: BlendIfWire | null }
  'layer.locks.set': Partial<LayerLocks>
  'adjustment.create': { readonly kind: AdjustKind; readonly lut?: readonly number[]; readonly name?: string; readonly index?: number } & Readonly<Record<string, unknown>>
  'adjustment.update': { readonly kind: AdjustKind; readonly lut?: readonly number[] } & Readonly<Record<string, unknown>>
  'layer.transform': { readonly matrix: readonly number[]; readonly resample: Resample; readonly fill?: Rgba }
  'layer.rasterize': Empty
  'layer.smart.convert': Empty
  'stroke.apply': {
    readonly tool: 'brush' | 'pencil' | 'eraser' | 'clone' | 'heal' | 'spot_heal' | 'dodge' | 'burn' | 'sponge' | 'blur' | 'sharpen' | 'smudge' | 'history' | 'color_replace'
    readonly source?: { readonly dx: number; readonly dy: number; readonly transform?: readonly [number, number, number, number, number, number] }
    readonly finger?: boolean
    readonly type?: SpotHealType
    readonly source_step?: number
    readonly source_snapshot?: number
    readonly range?: 'shadows' | 'midtones' | 'highlights'
    readonly mode?: 'saturate' | 'desaturate' | ReplaceMode
    readonly sampling?: 'continuous' | 'once' | 'swatch'
    readonly sample?: readonly number[]
    readonly limits?: 'contiguous' | 'discontiguous'
    readonly tolerance?: number
    readonly color: readonly number[]
    readonly size: number
    readonly hardness: number
    readonly angle?: number
    readonly roundness?: number
    readonly opacity: number
    readonly flow: number
    readonly clip: Rect | null
    readonly dabs: readonly number[]
    readonly dab_shapes?: readonly number[]
    readonly dab_opacity?: readonly number[]
    readonly tip?: { readonly w: number; readonly h: number; readonly binary_index: number; readonly offset?: number }
    readonly noise?: boolean
    readonly wet_edges?: boolean
    readonly texture?: {
      readonly w: number
      readonly h: number
      readonly binary_index: number
      readonly offset: number
      readonly scale: number
      readonly depth: number
      readonly mode: 'multiply' | 'subtract'
    }
  } & Channel
  'stroke.pattern': Omit<OpArgs['stroke.apply'], 'tool' | 'channel'> & {
    readonly w: number
    readonly h: number
    readonly binary_index: number
    readonly aligned: boolean
  }
  'fill.apply': { readonly color: Rgba; readonly rect?: Rect } & Channel
  'fill.flood': {
    readonly x: number
    readonly y: number
    readonly color: Rgba
    readonly tolerance: number
    readonly contiguous: boolean
    readonly sample: 'layer' | 'composite'
    readonly blend?: BlendMode
    readonly antialias?: boolean
  }
  'gradient.apply': {
    readonly kind: 'linear' | 'radial' | 'angle' | 'reflected' | 'diamond'
    readonly x0: number
    readonly y0: number
    readonly x1: number
    readonly y1: number
    readonly opacity: number
    readonly blend?: BlendMode
    readonly dither?: boolean
  } & GradientWire &
    Channel
  'pixels.clear': { readonly rect?: Rect }
  'pixels.move': { readonly dx: number; readonly dy: number; readonly fill?: Rgba }
  'image.place': { readonly name: string; readonly x: number; readonly y: number; readonly index?: number } & (
    | { readonly binary_index: number }
    | { readonly asset_id: string }
  )
  'canvas.resize': { readonly width: number; readonly height: number; readonly anchor: readonly [number, number]; readonly fill?: Rgba }
  'canvas.crop': Rect & { readonly delete_cropped?: boolean }
  'canvas.perspective_crop': { readonly matrix: readonly number[]; readonly width: number; readonly height: number; readonly resample?: 'bicubic' | 'bilinear' | 'nearest' }
  'canvas.reveal_all': { readonly fill?: Rgba }
  'canvas.trim': {
    readonly based_on: 'transparent' | 'top_left' | 'bottom_right'
    readonly top: boolean
    readonly bottom: boolean
    readonly left: boolean
    readonly right: boolean
  }
  'image.resize': { readonly width: number; readonly height: number; readonly resample: Resample }
  'layer.effects.visible': { readonly visible: boolean }
  'layer.effects.create_layers': Empty
  'document.global_light.set': { readonly angle?: number; readonly altitude?: number }
  'layers.stack': { readonly ids: readonly string[]; readonly mode: string; readonly name?: string }
  'layers.auto_blend': { readonly ids: readonly string[] }
  'layers.auto_align': { readonly ids: readonly string[]; readonly reference_id?: string; readonly chain?: boolean }
  'annotations.set': { readonly notes?: readonly import('./types.ts').DocNote[]; readonly counts?: readonly import('./types.ts').CountGroup[] }
  'layer.link': { readonly ids: readonly string[] }
  'layer.unlink': { readonly ids: readonly string[] }
  'layer.smart.replace': { readonly w: number; readonly h: number; readonly binary_index: number }
  'layer.perspective_warp': { readonly planes: readonly { readonly src: readonly number[]; readonly dst: readonly number[] }[] }
  'selection.from_bitmap': { readonly mode: SelectionMode; readonly rect: Rect; readonly binary_index: number }
  'selection.set': { readonly mode: SelectionMode; readonly shape: SelectionShape; readonly antialias: boolean; readonly feather: number }
  'selection.wand': {
    readonly x: number
    readonly y: number
    readonly tolerance: number
    readonly contiguous: boolean
    readonly sample: 'layer' | 'composite'
    readonly mode: SelectionMode
  }
  'selection.from_alpha': { readonly mode: SelectionMode }
  'selection.from_mask': { readonly mode: SelectionMode }
  'selection.invert': Empty
  'selection.feather': { readonly radius: number }
  'selection.refine': {
    readonly radius: number
    readonly smart_radius?: boolean
    readonly smooth: number
    readonly feather: number
    readonly contrast: number
    readonly shift: number
    readonly decontaminate?: number
    readonly strokes?: readonly RefineStroke[]
    readonly show_edge?: boolean
    readonly name?: string
    readonly output: 'selection' | 'layer_mask' | 'new_layer' | 'new_layer_mask'
  }
  'selection.translate': { readonly dx: number; readonly dy: number }
  'selection.clear': Empty
  'selection.reselect': Empty
  'selection.color_range': {
    readonly range?: 'sampled' | 'highlights' | 'midtones' | 'shadows'
    readonly colors?: ReadonlyArray<readonly [number, number, number]>
    readonly fuzziness?: number
    readonly sample?: 'composite' | 'layer'
    readonly mode?: SelectionMode
  }
  'selection.focus_area': { readonly range?: number; readonly noise?: number; readonly soften: boolean; readonly mode: SelectionMode }
  'selection.transform': { readonly matrix: readonly number[]; readonly resample: Resample }
  'selection.modify': { readonly kind: 'expand' | 'contract' | 'border' | 'smooth'; readonly radius: number }
  'stroke.selection': { readonly width: number; readonly color: readonly [number, number, number]; readonly location: 'inside' | 'center' | 'outside'; readonly opacity?: number }
  'selection.load': { readonly channel_id: string; readonly invert?: boolean; readonly mode?: SelectionMode }
  'channel.save': { readonly name?: string; readonly channel_id?: string; readonly mode?: SelectionMode }
  'channel.rename': { readonly channel_id: string; readonly name: string }
  'channel.delete': { readonly channel_id: string }
  'channel.create': { readonly name?: string; readonly fill?: 'black' | 'white' }
  'channel.duplicate': { readonly channel_id: string; readonly name?: string }
  'quickmask.enter': ChannelOptionsWire
  'channel.options': ChannelOptionsWire & { readonly channel_id: string; readonly name?: string }
  'quickmask.exit': Empty
  'path.set': { readonly path_id?: string; readonly name?: string; readonly subpaths: readonly Subpath[] }
  'path.rename': { readonly path_id: string; readonly name: string }
  'path.delete': { readonly path_id: string }
  'path.fill': { readonly path_id: string; readonly color: Rgba }
  'path.from_selection': { readonly tolerance?: number; readonly name?: string }
  'selection.from_path': { readonly path_id: string; readonly mode?: SelectionMode; readonly feather?: number; readonly antialias?: boolean }
  'adjust.apply': { readonly kind: AdjustKind; readonly lut?: readonly number[] } & Channel & Readonly<Record<string, unknown>>
  'adjust.auto': { readonly mode: 'tone' | 'contrast' | 'color' | 'equalize' }
  'layer.clip.set': { readonly clipped: boolean }
  'fill.pattern': { readonly w: number; readonly h: number; readonly opacity: number; readonly binary_index: number }
  'filter.liquify': { readonly gw: number; readonly gh: number; readonly binary_index: number }
  'layer.warp': { readonly points: readonly number[]; readonly box: Rect }
  'layer.content_aware_scale': { readonly box: Rect; readonly target: Rect }
  'history.snapshot.restore': { readonly index: number }
  'document.comps.set': { readonly comps: readonly LayerComp[] }
  'document.info.set': { readonly info: Omit<DocInfo, 'copyright_status'> & { readonly copyright_status?: 'unknown' | 'copyrighted' | 'public' } }
  'document.guides.set': { readonly h: readonly number[]; readonly v: readonly number[] }
  'layer.smart.filter.set': { readonly index: number; readonly enabled?: boolean; readonly args?: Readonly<Record<string, unknown>> }
  'layer.smart.filter.delete': { readonly index: number }
  'history.fade': { readonly step: number; readonly opacity: number; readonly mode: BlendMode }
  'selection.quick': {
    readonly size: number
    readonly dabs: readonly number[]
    readonly mode: 'replace' | 'add' | 'subtract' | 'intersect'
    readonly sample: 'layer' | 'composite'
    readonly enhance_edge?: boolean
  }
  'selection.object': {
    readonly shape: SelectionShape
    readonly mode: SelectionMode
    readonly sample: 'layer' | 'composite'
    readonly hard_edge?: boolean
    readonly object_subtract?: boolean
  }
  'selection.subject': { readonly mode: SelectionMode; readonly sample: 'layer' | 'composite'; readonly hard_edge?: boolean; readonly backend?: 'classic' | 'model' }
  'selection.grow': { readonly tolerance: number; readonly similar: boolean; readonly sample: 'layer' | 'composite' }
  'pixels.background_erase': { readonly dabs: readonly number[]; readonly size: number; readonly hardness: number; readonly tolerance: number; readonly sampling: 'continuous' | 'once'; readonly limits: 'contiguous' | 'discontiguous'; readonly protect?: readonly number[] }
  'pixels.magic_erase': { readonly x: number; readonly y: number; readonly tolerance: number; readonly contiguous: boolean; readonly antialias: boolean; readonly opacity: number; readonly sample: 'layer' | 'composite' }
  'filter.apply': { readonly channel?: 'mask' } & (
    | { readonly kind: 'gaussian_blur'; readonly radius: number }
    | { readonly kind: 'unsharp_mask'; readonly radius: number; readonly amount: number; readonly threshold: number }
    | { readonly kind: 'box_blur'; readonly radius: number }
    | { readonly kind: 'motion_blur'; readonly angle: number; readonly distance: number }
    | { readonly kind: 'high_pass'; readonly radius: number }
    | { readonly kind: 'minimum' | 'maximum'; readonly radius: number }
    | { readonly kind: 'emboss'; readonly angle: number; readonly height: number; readonly amount: number }
    | { readonly kind: 'find_edges' }
    | { readonly kind: 'twirl'; readonly angle: number }
    | { readonly kind: 'pinch' | 'spherize'; readonly amount: number }
    | { readonly kind: 'polar'; readonly mode: 'rect_to_polar' | 'polar_to_rect' }
    | { readonly kind: 'ripple'; readonly amount: number; readonly wavelength: number }
    | { readonly kind: 'mosaic'; readonly cell: number }
    | { readonly kind: 'crystallize'; readonly cell: number }
    | { readonly kind: 'median'; readonly radius: number }
    | { readonly kind: 'sharpen_edges' }
    | ({ readonly kind: 'lighting_effects' } & Omit<LightingSpec, 'color' | 'colorize'> & { readonly color: readonly number[]; readonly colorize: readonly number[] })
    | ({ readonly kind: 'tree' } & TreeSpec)
    | ({ readonly kind: 'flame' } & Omit<FlameSpec, 'color'> & { readonly color?: readonly number[]; readonly subpaths: readonly Subpath[] })
    | ({ readonly kind: 'picture_frame' } & Omit<FrameSpec, 'color' | 'accent'> & { readonly color: readonly number[]; readonly accent: readonly number[] })
    | { readonly kind: 'ntsc_colors' }
    | { readonly kind: 'de_interlace'; readonly eliminate: 'odd' | 'even'; readonly create: 'duplication' | 'interpolation' }
    | { readonly kind: 'shear'; readonly points: readonly (readonly [number, number])[]; readonly undefined: 'wrap' | 'repeat' }
    | { readonly kind: 'displace'; readonly horizontal: number; readonly vertical: number; readonly map: 'stretch' | 'tile'; readonly undefined: 'wrap' | 'repeat'; readonly map_id: string }
    | { readonly kind: 'shape_blur'; readonly radius: number; readonly shape: readonly Subpath[] }
    | {
        readonly kind: 'extrude'
        readonly type: 'blocks' | 'pyramids'
        readonly size: number
        readonly depth: number
        readonly depth_mode: 'random' | 'level'
        readonly solid: boolean
        readonly mask_incomplete: boolean
        readonly seed: number
      }
    | { readonly kind: 'surface_blur'; readonly radius: number; readonly threshold: number }
    | ({ readonly kind: 'camera_raw' } & Readonly<Partial<Record<RawSetting, number>>>)
    | {
        readonly kind: 'smart_sharpen'
        readonly amount: number
        readonly radius: number
        readonly reduce_noise: number
        readonly remove: 'gaussian' | 'lens' | 'motion'
        readonly angle: number
      }
    | { readonly kind: 'reduce_noise'; readonly strength: number; readonly preserve: number; readonly color: number; readonly sharpen: number }
    | { readonly kind: 'color_halftone'; readonly radius: number; readonly channel1: number; readonly channel2: number; readonly channel3: number }
    | ({ readonly kind: 'hdr_toning' } & Readonly<Partial<Record<HdrSetting, number>>>)
    | ({ readonly kind: 'lens_correction' } & Readonly<Partial<Record<LensSetting, number>>>)
    | { readonly kind: 'cutout'; readonly levels: number; readonly simplicity: number; readonly fidelity: number }
    | { readonly kind: 'poster_edges'; readonly thickness: number; readonly intensity: number; readonly posterization: number }
    | { readonly kind: 'glowing_edges'; readonly width: number; readonly brightness: number; readonly smoothness: number }
    | { readonly kind: 'photocopy'; readonly detail: number; readonly darkness: number }
    | { readonly kind: 'grain'; readonly intensity: number; readonly contrast: number }
    | { readonly kind: 'glass'; readonly distortion: number; readonly smoothness: number; readonly scaling: number }
    | { readonly kind: 'film_grain'; readonly grain: number; readonly highlight_area: number; readonly intensity: number }
    | { readonly kind: 'accented_edges'; readonly edge_width: number; readonly edge_brightness: number; readonly smoothness: number }
    | { readonly kind: 'dark_strokes'; readonly balance: number; readonly black_intensity: number; readonly white_intensity: number }
    | { readonly kind: 'spatter'; readonly spray_radius: number; readonly smoothness: number }
    | {
        readonly kind: 'stained_glass'
        readonly cell_size: number
        readonly border_thickness: number
        readonly light_intensity: number
        readonly foreground: readonly [number, number, number]
      }
    | { readonly kind: 'craquelure'; readonly crack_spacing: number; readonly crack_depth: number; readonly crack_brightness: number }
    | { readonly kind: 'mosaic_tiles'; readonly tile_size: number; readonly grout_width: number; readonly lighten_grout: number }
    | { readonly kind: 'patchwork'; readonly square_size: number; readonly relief: number }
    | ({ readonly kind: 'charcoal'; readonly thickness: number; readonly detail: number; readonly balance: number } & SketchColors)
    | ({ readonly kind: 'chalk_charcoal'; readonly charcoal_area: number; readonly chalk_area: number; readonly pressure: number } & SketchColors)
    | ({ readonly kind: 'bas_relief'; readonly detail: number; readonly smoothness: number; readonly light: number } & SketchColors)
    | { readonly kind: 'chrome'; readonly detail: number; readonly smoothness: number }
    | ({ readonly kind: 'graphic_pen'; readonly stroke_length: number; readonly balance: number; readonly direction: number } & SketchColors)
    | ({ readonly kind: 'halftone_pattern'; readonly size: number; readonly contrast: number; readonly pattern: number } & SketchColors)
    | ({ readonly kind: 'plaster'; readonly image_balance: number; readonly smoothness: number; readonly light: number } & SketchColors)
    | { readonly kind: 'water_paper'; readonly fiber_length: number; readonly brightness: number; readonly contrast: number }
    | ({ readonly kind: 'conte_crayon'; readonly foreground_level: number; readonly background_level: number } & SketchColors)
    | { readonly kind: 'angled_strokes'; readonly direction_balance: number; readonly stroke_length: number; readonly sharpness: number }
    | { readonly kind: 'sprayed_strokes'; readonly stroke_length: number; readonly spray_radius: number; readonly direction: number }
    | { readonly kind: 'sumi_e'; readonly stroke_width: number; readonly stroke_pressure: number; readonly contrast: number }
    | {
        readonly kind: 'colored_pencil'
        readonly pencil_width: number
        readonly stroke_pressure: number
        readonly paper_brightness: number
        readonly background: readonly [number, number, number]
      }
    | { readonly kind: 'fresco'; readonly brush_size: number; readonly brush_detail: number; readonly texture: number }
    | { readonly kind: 'rough_pastels'; readonly stroke_length: number; readonly stroke_detail: number; readonly relief: number }
    | { readonly kind: 'smudge_stick'; readonly stroke_length: number; readonly highlight_area: number; readonly intensity: number }
    | { readonly kind: 'underpainting'; readonly brush_size: number; readonly texture_coverage: number; readonly relief: number }
    | { readonly kind: 'texturizer'; readonly scaling: number; readonly relief: number; readonly texture: number }
    | { readonly kind: 'paint_daubs'; readonly brush_size: number; readonly sharpness: number; readonly brush_type: number }
    | { readonly kind: 'palette_knife'; readonly stroke_size: number; readonly stroke_detail: number; readonly softness: number }
    | { readonly kind: 'sponge'; readonly brush_size: number; readonly definition: number; readonly smoothness: number }
    | { readonly kind: 'neon_glow'; readonly glow_size: number; readonly glow_brightness: number; readonly color?: readonly [number, number, number] }
    | { readonly kind: 'crosshatch'; readonly stroke_length: number; readonly sharpness: number; readonly strength: number }
    | { readonly kind: 'dry_brush'; readonly brush_size: number; readonly brush_detail: number; readonly texture: number }
    | { readonly kind: 'plastic_wrap'; readonly highlight_strength: number; readonly detail: number; readonly smoothness: number }
    | { readonly kind: 'watercolor'; readonly brush_detail: number; readonly shadow_intensity: number; readonly texture: number }
    | ({ readonly kind: 'stamp'; readonly light_dark_balance: number; readonly smoothness: number } & SketchColors)
    | ({ readonly kind: 'torn_edges'; readonly image_balance: number; readonly smoothness: number; readonly contrast: number } & SketchColors)
    | ({ readonly kind: 'reticulation'; readonly density: number; readonly foreground_level: number; readonly background_level: number } & SketchColors)
    | ({ readonly kind: 'note_paper'; readonly image_balance: number; readonly graininess: number; readonly relief: number } & SketchColors)
    | { readonly kind: 'ocean_ripple'; readonly ripple_size: number; readonly ripple_magnitude: number }
    | {
        readonly kind: 'diffuse_glow'
        readonly graininess: number
        readonly glow_amount: number
        readonly clear_amount: number
        readonly background: readonly [number, number, number]
      }
    | { readonly kind: 'ink_outlines'; readonly stroke_length: number; readonly dark: number; readonly light: number }
    | {
        readonly kind: 'smart_blur'
        readonly radius: number
        readonly threshold: number
        readonly quality: 'low' | 'medium' | 'high'
        readonly mode: 'normal' | 'edge_only' | 'overlay_edge'
      }
    | {
        readonly kind: 'color_lookup'
        readonly size: number
        readonly table: readonly number[]
        readonly domain_min?: readonly [number, number, number]
        readonly domain_max?: readonly [number, number, number]
      }
    | { readonly kind: 'facet' }
    | { readonly kind: 'fragment' }
    | { readonly kind: 'mezzotint'; readonly type: MezzotintType; readonly seed: number }
    | ({ readonly kind: 'lens_blur' } & LensBlur)
    | {
        readonly kind: 'radial_blur'
        readonly amount: number
        readonly method: 'spin' | 'zoom'
        readonly quality: 'draft' | 'good' | 'best'
        readonly center_x: number
        readonly center_y: number
      }
    | { readonly kind: 'oil_paint'; readonly stylization: number; readonly cleanliness: number; readonly shine: number; readonly angle: number }
    | { readonly kind: 'field_blur'; readonly pins: ReadonlyArray<readonly [number, number, number]> }
    | {
        readonly kind: 'iris_blur'
        readonly x: number
        readonly y: number
        readonly angle: number
        readonly rx: number
        readonly ry: number
        readonly focus: number
        readonly blur: number
      }
    | {
        readonly kind: 'tilt_shift'
        readonly x: number
        readonly y: number
        readonly angle: number
        readonly focus: number
        readonly transition: number
        readonly blur: number
      }
    | { readonly kind: 'lens_flare'; readonly x: number; readonly y: number; readonly brightness: number; readonly lens: LensType }
    | {
        readonly kind: 'shadows_highlights'
        readonly shadows_amount: number
        readonly shadows_tone: number
        readonly shadows_radius: number
        readonly highlights_amount: number
        readonly highlights_tone: number
        readonly highlights_radius: number
      }
    | { readonly kind: 'dust_scratches'; readonly radius: number; readonly threshold: number }
    | { readonly kind: 'custom'; readonly kernel: readonly number[]; readonly scale: number; readonly offset: number }
    | { readonly kind: 'tiles'; readonly count: number; readonly max_offset: number; readonly background: readonly [number, number, number] }
    | { readonly kind: 'trace_contour'; readonly level: number; readonly edge: 'lower' | 'upper' }
    | { readonly kind: 'diffuse' }
    | { readonly kind: 'hsb_hsl'; readonly mode: 'hsb' | 'hsl' }
    | { readonly kind: 'offset'; readonly horizontal: number; readonly vertical: number; readonly undefined: 'transparent' | 'repeat' | 'wrap' }
    | { readonly kind: 'wind'; readonly method: 'wind' | 'blast'; readonly direction: 'left' | 'right' }
    | { readonly kind: 'blur' | 'blur_more' | 'sharpen' | 'sharpen_more' | 'average' | 'despeckle' }
    | { readonly kind: 'pointillize'; readonly cell: number; readonly background: readonly [number, number, number] }
    | { readonly kind: 'wave'; readonly wavelength: number; readonly amplitude: number; readonly type: 'sine' | 'triangle' | 'square' }
    | { readonly kind: 'zigzag'; readonly amount: number; readonly ridges: number; readonly style: 'around_center' | 'out_from_center' | 'pond_ripples' }
    | { readonly kind: 'solarize' }
    | { readonly kind: 'fibers'; readonly variance: number; readonly strength: number; readonly seed: number; readonly foreground: readonly [number, number, number]; readonly background: readonly [number, number, number] }
    | { readonly kind: 'clouds' | 'difference_clouds'; readonly seed: number; readonly foreground: readonly [number, number, number]; readonly background: readonly [number, number, number] }
    | { readonly kind: 'add_noise'; readonly amount: number; readonly distribution: 'uniform' | 'gaussian'; readonly monochromatic: boolean; readonly seed: number }
  )
  'mask.add': { readonly from: 'reveal_all' | 'hide_all' | 'selection' | 'selection_inverse' }
  'mask.delete': Empty
  'mask.apply': Empty
  'mask.enable': { readonly enabled: boolean }
  'mask.properties': { readonly density?: number; readonly feather?: number }
  'mask.link': { readonly linked: boolean }
  'vector_mask.link': { readonly linked: boolean }
  'vector_mask.add': { readonly from: 'reveal_all' | 'hide_all' | 'path'; readonly path_id?: string; readonly subpaths?: readonly Subpath[] }
  'vector_mask.delete': Empty
  'vector_mask.enable': { readonly enabled: boolean }
  'vector_mask.properties': { readonly density?: number; readonly feather?: number; readonly invert?: boolean }
  'vector_mask.rasterize': Empty
  'text.create': { readonly name: string; readonly text: TextSpec; readonly rect?: Rect; readonly index?: number; readonly parent?: string; readonly binary_index?: number }
  'text.update': { readonly text: TextSpec; readonly rect?: Rect; readonly binary_index?: number }
}

export type OpName = keyof OpArgs

export type SpotHealType = 'content_aware' | 'texture' | 'proximity'

export interface RefineStroke {
  readonly kind: 'refine' | 'add' | 'subtract'
  readonly size: number
  readonly points: readonly number[]
}

export interface RemoveStroke {
  readonly size: number
  readonly dabs: readonly number[]
}

export type EditOp = { [K in OpName]: { readonly op: K; readonly target_id: string; readonly args: OpArgs[K] } }[OpName]

const OP_TABLE: Record<OpName, true> = {
  'layer.create': true,
  'layer.delete': true,
  'layer.duplicate': true,
  'layer.color.set': true,
  'layer.rename': true,
  'layer.opacity.set': true,
  'layer.visibility.set': true,
  'layer.blend.set': true,
  'layer.reorder': true,
  'layer.translate': true,
  'layer.merge_down': true,
  'layer.merge': true,
  'layer.stamp': true,
  'layer.move': true,
  'layer.group': true,
  'layer.ungroup': true,
  'artboard.create': true,
  'artboard.set': true,
  'layer.style.set': true,
  'shape.create': true,
  'shape.update': true,
  'fill_layer.create': true,
  'fill_layer.update': true,
  'image.mode': true,
  'image.rotate': true,
  'fill.content_aware': true,
  'patch.apply': true,
  'stroke.remove': true,
  'adjust.match_color': true,
  'image.apply': true,
  'image.calculations': true,
  'layer.matting': true,
  'red_eye.apply': true,
  'image.assign_profile': true,
  'image.convert_profile': true,
  'layer.via_copy': true,
  'pixels.paste': true,
  'layer.fill.set': true,
  'layer.blend_if.set': true,
  'layer.locks.set': true,
  'adjustment.create': true,
  'adjustment.update': true,
  'layer.transform': true,
  'layer.rasterize': true,
  'layer.smart.convert': true,
  'stroke.apply': true,
  'stroke.pattern': true,
  'fill.apply': true,
  'fill.flood': true,
  'gradient.apply': true,
  'pixels.clear': true,
  'pixels.move': true,
  'image.place': true,
  'canvas.resize': true,
  'canvas.crop': true,
  'canvas.perspective_crop': true,
  'canvas.reveal_all': true,
  'canvas.trim': true,
  'image.resize': true,
  'selection.set': true,
  'selection.from_bitmap': true,
  'layer.perspective_warp': true,
  'layer.smart.replace': true,
  'layer.link': true,
  'annotations.set': true,
  'layers.auto_align': true,
  'layers.auto_blend': true,
  'layers.stack': true,
  'document.global_light.set': true,
  'layer.effects.visible': true,
  'layer.effects.create_layers': true,
  'layer.unlink': true,
  'selection.wand': true,
  'selection.from_alpha': true,
  'selection.from_mask': true,
  'selection.invert': true,
  'selection.feather': true,
  'selection.refine': true,
  'selection.translate': true,
  'selection.clear': true,
  'selection.reselect': true,
  'selection.color_range': true,
  'selection.focus_area': true,
  'selection.modify': true,
  'selection.transform': true,
  'stroke.selection': true,
  'selection.load': true,
  'channel.save': true,
  'channel.rename': true,
  'channel.delete': true,
  'channel.create': true,
  'channel.duplicate': true,
  'quickmask.enter': true,
  'channel.options': true,
  'quickmask.exit': true,
  'path.set': true,
  'path.rename': true,
  'path.delete': true,
  'path.fill': true,
  'path.from_selection': true,
  'selection.from_path': true,
  'adjust.apply': true,
  'adjust.auto': true,
  'pixels.magic_erase': true,
  'pixels.background_erase': true,
  'layer.clip.set': true,
  'selection.grow': true,
  'selection.quick': true,
  'selection.object': true,
  'selection.subject': true,
  'history.fade': true,
  'fill.pattern': true,
  'filter.liquify': true,
  'layer.warp': true,
  'layer.content_aware_scale': true,
  'history.snapshot.restore': true,
  'document.comps.set': true,
  'document.info.set': true,
  'document.guides.set': true,
  'layer.smart.filter.set': true,
  'layer.smart.filter.delete': true,
  'filter.apply': true,
  'mask.add': true,
  'mask.delete': true,
  'mask.apply': true,
  'mask.enable': true,
  'mask.properties': true,
  'mask.link': true,
  'vector_mask.link': true,
  'vector_mask.add': true,
  'vector_mask.delete': true,
  'vector_mask.enable': true,
  'vector_mask.properties': true,
  'vector_mask.rasterize': true,
  'text.create': true,
  'text.update': true,
}

export const OP_NAMES = Object.keys(OP_TABLE) as OpName[]

export function op<K extends OpName>(name: K, target: string, args: OpArgs[K]): EditOp {
  return { op: name, target_id: target, args } as EditOp
}

export function protocolDrift(workerOps: readonly string[]): { missing: string[]; unknown: string[] } {
  const worker = new Set(workerOps)
  const page = new Set<string>(OP_NAMES)
  return { missing: OP_NAMES.filter((n) => !worker.has(n)), unknown: workerOps.filter((n) => !page.has(n)) }
}

import type { OpArgs } from './ops.ts'
import type { FilterPreview, Rgb } from './types.ts'

type FilterArgs = OpArgs['filter.apply']

const WHITE: [number, number, number] = [255, 255, 255]

function sketchColors(f: FilterPreview): { foreground: Rgb; background: Rgb } {
  return { foreground: f.foreground ?? BLACK, background: f.background ?? WHITE }
}
const BLACK: [number, number, number] = [0, 0, 0]
const round = Math.round

const FILTER_ARGS: { readonly [K in Exclude<FilterPreview['kind'], 'warp' | 'field'>]: (f: FilterPreview) => FilterArgs } = {
  gaussian_blur: (f) => ({ kind: 'gaussian_blur', radius: f.radius }),
  unsharp_mask: (f) => ({ kind: 'unsharp_mask', radius: f.radius, amount: f.amount ?? 1, threshold: f.threshold ?? 0 }),
  box_blur: (f) => ({ kind: 'box_blur', radius: round(f.radius) }),
  motion_blur: (f) => ({ kind: 'motion_blur', angle: f.angle ?? 0, distance: f.distance ?? 10 }),
  add_noise: (f) => ({ kind: 'add_noise', amount: f.amount ?? 0.1, distribution: f.distribution ?? 'uniform', monochromatic: !!f.monochromatic, seed: f.seed ?? 0 }),
  high_pass: (f) => ({ kind: 'high_pass', radius: f.radius }),
  minimum: (f) => ({ kind: 'minimum', radius: round(f.radius) }),
  maximum: (f) => ({ kind: 'maximum', radius: round(f.radius) }),
  emboss: (f) => ({ kind: 'emboss', angle: f.angle ?? 135, height: f.height ?? 3, amount: f.amount ?? 1 }),
  find_edges: () => ({ kind: 'find_edges' }),
  twirl: (f) => ({ kind: 'twirl', angle: f.angle ?? 50 }),
  pinch: (f) => ({ kind: 'pinch', amount: f.amount ?? 0.5 }),
  spherize: (f) => ({ kind: 'spherize', amount: f.amount ?? 0.5 }),
  polar: (f) => ({ kind: 'polar', mode: f.mode ?? 'rect_to_polar' }),
  ripple: (f) => ({ kind: 'ripple', amount: f.amount ?? 1, wavelength: f.wavelength ?? 16 }),
  clouds: (f) => ({ kind: 'clouds', seed: f.seed ?? 0, foreground: f.foreground ?? BLACK, background: f.background ?? WHITE }),
  difference_clouds: (f) => ({ kind: 'difference_clouds', seed: f.seed ?? 0, foreground: f.foreground ?? BLACK, background: f.background ?? WHITE }),
  mosaic: (f) => ({ kind: 'mosaic', cell: round(f.cell ?? 8) }),
  solarize: () => ({ kind: 'solarize' }),
  wave: (f) => ({ kind: 'wave', wavelength: round(f.wavelength ?? 40), amplitude: round(f.amplitude ?? 10), type: f.waveType ?? 'sine' }),
  zigzag: (f) => ({ kind: 'zigzag', amount: f.amount ?? 0.1, ridges: round(f.ridges ?? 5), style: f.zigStyle ?? 'pond_ripples' }),
  crystallize: (f) => ({ kind: 'crystallize', cell: round(f.cell ?? 10) }),
  pointillize: (f) => ({ kind: 'pointillize', cell: round(f.cell ?? 8), background: f.background ?? WHITE }),
  blur: () => ({ kind: 'blur' }),
  blur_more: () => ({ kind: 'blur_more' }),
  sharpen: () => ({ kind: 'sharpen' }),
  sharpen_more: () => ({ kind: 'sharpen_more' }),
  average: () => ({ kind: 'average' }),
  median: (f) => ({ kind: 'median', radius: round(f.radius) }),
  sharpen_edges: () => ({ kind: 'sharpen_edges' }),
  lighting_effects: (f) => {
    const l = f.lighting!
    return { kind: 'lighting_effects', ...l, color: [...l.color], colorize: [...l.colorize] }
  },
  tree: (f) => ({ kind: 'tree', ...f.tree! }),
  flame: (f) => ({ kind: 'flame', ...f.flame!, ...(f.flame!.color ? { color: [...f.flame!.color] } : {}) }),
  picture_frame: (f) => ({ kind: 'picture_frame', ...f.frame!, color: [...f.frame!.color], accent: [...f.frame!.accent] }),
  ntsc_colors: () => ({ kind: 'ntsc_colors' }),
  de_interlace: (f) => ({ kind: 'de_interlace', eliminate: f.deinterlace?.eliminate ?? 'odd', create: f.deinterlace?.create ?? 'interpolation' }),
  displace: (f) => {
    const d = f.displace
    return { kind: 'displace', horizontal: d?.horizontal ?? 10, vertical: d?.vertical ?? 10, map: d?.map ?? 'stretch', undefined: d?.undefined ?? 'repeat', map_id: d?.mapId ?? '' }
  },
  shape_blur: (f) => ({ kind: 'shape_blur', radius: round(f.radius), shape: f.shapeKernel ?? [] }),
  extrude: (f) => {
    const e = f.extrude
    return {
      kind: 'extrude',
      type: e?.type ?? 'blocks',
      size: e?.size ?? 30,
      depth: e?.depth ?? 30,
      depth_mode: e?.depthMode ?? 'random',
      solid: !!e?.solid,
      mask_incomplete: !!e?.maskIncomplete,
      seed: f.seed ?? 0,
    }
  },
  shear: (f) => ({ kind: 'shear', points: f.shear?.points ?? [[0, 0], [1, 0]], undefined: f.shear?.undefined ?? 'wrap' }),
  camera_raw: (f) => ({ kind: 'camera_raw', ...(f.raw ?? {}) }),
  smart_sharpen: (f) => ({
    kind: 'smart_sharpen',
    amount: f.smart?.amount ?? 100,
    radius: Math.max(0.1, f.smart?.radius ?? 1),
    reduce_noise: round(f.smart?.reduceNoise ?? 0),
    remove: f.smart?.remove ?? 'gaussian',
    angle: f.smart?.angle ?? 0,
  }),
  color_halftone: (f) => ({
    kind: 'color_halftone',
    radius: Math.round(Math.min(127, Math.max(4, f.radius))),
    channel1: f.screen?.[0] ?? 108,
    channel2: f.screen?.[1] ?? 162,
    channel3: f.screen?.[2] ?? 90,
  }),
  hdr_toning: (f) => ({ kind: 'hdr_toning', ...(f.hdr ?? {}) }),
  lens_correction: (f) => ({ kind: 'lens_correction', ...(f.lens ?? {}) }),
  cutout: (f) => ({ kind: 'cutout', levels: f.art?.[0] ?? 4, simplicity: f.art?.[1] ?? 4, fidelity: f.art?.[2] ?? 2 }),
  poster_edges: (f) => ({ kind: 'poster_edges', thickness: f.art?.[0] ?? 2, intensity: f.art?.[1] ?? 1, posterization: f.art?.[2] ?? 2 }),
  photocopy: (f) => ({ kind: 'photocopy', detail: f.art?.[0] ?? 7, darkness: f.art?.[1] ?? 8 }),
  glass: (f) => ({ kind: 'glass', distortion: f.art?.[0] ?? 5, smoothness: f.art?.[1] ?? 3, scaling: f.art?.[2] ?? 100 }),
  ocean_ripple: (f) => ({ kind: 'ocean_ripple', ripple_size: f.art?.[0] ?? 9, ripple_magnitude: f.art?.[1] ?? 9 }),
  diffuse_glow: (f) => ({
    kind: 'diffuse_glow',
    graininess: f.art?.[0] ?? 6,
    glow_amount: f.art?.[1] ?? 10,
    clear_amount: f.art?.[2] ?? 15,
    background: f.background ?? WHITE,
  }),
  stamp: (f) => ({ kind: 'stamp', light_dark_balance: f.art?.[0] ?? 25, smoothness: f.art?.[1] ?? 5, ...sketchColors(f) }),
  torn_edges: (f) => ({ kind: 'torn_edges', image_balance: f.art?.[0] ?? 25, smoothness: f.art?.[1] ?? 11, contrast: f.art?.[2] ?? 17, ...sketchColors(f) }),
  reticulation: (f) => ({
    kind: 'reticulation',
    density: f.art?.[0] ?? 12,
    foreground_level: f.art?.[1] ?? 40,
    background_level: f.art?.[2] ?? 5,
    ...sketchColors(f),
  }),
  note_paper: (f) => ({ kind: 'note_paper', image_balance: f.art?.[0] ?? 25, graininess: f.art?.[1] ?? 10, relief: f.art?.[2] ?? 11, ...sketchColors(f) }),
  film_grain: (f) => ({ kind: 'film_grain', grain: f.art?.[0] ?? 4, highlight_area: f.art?.[1] ?? 0, intensity: f.art?.[2] ?? 10 }),
  dry_brush: (f) => ({ kind: 'dry_brush', brush_size: f.art?.[0] ?? 2, brush_detail: f.art?.[1] ?? 8, texture: f.art?.[2] ?? 1 }),
  plastic_wrap: (f) => ({ kind: 'plastic_wrap', highlight_strength: f.art?.[0] ?? 15, detail: f.art?.[1] ?? 9, smoothness: f.art?.[2] ?? 7 }),
  watercolor: (f) => ({ kind: 'watercolor', brush_detail: f.art?.[0] ?? 9, shadow_intensity: f.art?.[1] ?? 1, texture: f.art?.[2] ?? 1 }),
  accented_edges: (f) => ({ kind: 'accented_edges', edge_width: f.art?.[0] ?? 2, edge_brightness: f.art?.[1] ?? 38, smoothness: f.art?.[2] ?? 5 }),
  dark_strokes: (f) => ({ kind: 'dark_strokes', balance: f.art?.[0] ?? 5, black_intensity: f.art?.[1] ?? 6, white_intensity: f.art?.[2] ?? 2 }),
  spatter: (f) => ({ kind: 'spatter', spray_radius: f.art?.[0] ?? 10, smoothness: f.art?.[1] ?? 5 }),
  crosshatch: (f) => ({ kind: 'crosshatch', stroke_length: f.art?.[0] ?? 9, sharpness: f.art?.[1] ?? 6, strength: f.art?.[2] ?? 1 }),
  stained_glass: (f) => ({
    kind: 'stained_glass',
    cell_size: f.art?.[0] ?? 10,
    border_thickness: f.art?.[1] ?? 4,
    light_intensity: f.art?.[2] ?? 3,
    foreground: f.foreground ?? BLACK,
  }),
  craquelure: (f) => ({ kind: 'craquelure', crack_spacing: f.art?.[0] ?? 15, crack_depth: f.art?.[1] ?? 6, crack_brightness: f.art?.[2] ?? 9 }),
  mosaic_tiles: (f) => ({ kind: 'mosaic_tiles', tile_size: f.art?.[0] ?? 12, grout_width: f.art?.[1] ?? 3, lighten_grout: f.art?.[2] ?? 9 }),
  patchwork: (f) => ({ kind: 'patchwork', square_size: f.art?.[0] ?? 4, relief: f.art?.[1] ?? 8 }),
  charcoal: (f) => ({ kind: 'charcoal', thickness: f.art?.[0] ?? 1, detail: f.art?.[1] ?? 5, balance: f.art?.[2] ?? 50, ...sketchColors(f) }),
  chalk_charcoal: (f) => ({
    kind: 'chalk_charcoal',
    charcoal_area: f.art?.[0] ?? 6,
    chalk_area: f.art?.[1] ?? 6,
    pressure: f.art?.[2] ?? 1,
    ...sketchColors(f),
  }),
  bas_relief: (f) => ({ kind: 'bas_relief', detail: f.art?.[0] ?? 13, smoothness: f.art?.[1] ?? 3, light: f.art?.[2] ?? 0, ...sketchColors(f) }),
  chrome: (f) => ({ kind: 'chrome', detail: f.art?.[0] ?? 4, smoothness: f.art?.[1] ?? 7 }),
  paint_daubs: (f) => ({ kind: 'paint_daubs', brush_size: f.art?.[0] ?? 8, sharpness: f.art?.[1] ?? 7, brush_type: f.art?.[2] ?? 0 }),
  palette_knife: (f) => ({ kind: 'palette_knife', stroke_size: f.art?.[0] ?? 25, stroke_detail: f.art?.[1] ?? 3, softness: f.art?.[2] ?? 0 }),
  sponge: (f) => ({ kind: 'sponge', brush_size: f.art?.[0] ?? 2, definition: f.art?.[1] ?? 12, smoothness: f.art?.[2] ?? 5 }),
  neon_glow: (f) => ({ kind: 'neon_glow', glow_size: f.art?.[0] ?? 5, glow_brightness: f.art?.[1] ?? 15, ...(f.foreground ? { color: f.foreground } : {}) }),
  graphic_pen: (f) => ({
    kind: 'graphic_pen',
    stroke_length: f.art?.[0] ?? 15,
    balance: f.art?.[1] ?? 50,
    direction: f.art?.[2] ?? 0,
    ...sketchColors(f),
  }),
  halftone_pattern: (f) => ({ kind: 'halftone_pattern', size: f.art?.[0] ?? 1, contrast: f.art?.[1] ?? 5, pattern: f.art?.[2] ?? 0, ...sketchColors(f) }),
  plaster: (f) => ({ kind: 'plaster', image_balance: f.art?.[0] ?? 20, smoothness: f.art?.[1] ?? 2, light: f.art?.[2] ?? 4, ...sketchColors(f) }),
  water_paper: (f) => ({ kind: 'water_paper', fiber_length: f.art?.[0] ?? 15, brightness: f.art?.[1] ?? 60, contrast: f.art?.[2] ?? 80 }),
  conte_crayon: (f) => ({ kind: 'conte_crayon', foreground_level: f.art?.[0] ?? 11, background_level: f.art?.[1] ?? 7, ...sketchColors(f) }),
  angled_strokes: (f) => ({ kind: 'angled_strokes', direction_balance: f.art?.[0] ?? 50, stroke_length: f.art?.[1] ?? 15, sharpness: f.art?.[2] ?? 3 }),
  sprayed_strokes: (f) => ({ kind: 'sprayed_strokes', stroke_length: f.art?.[0] ?? 12, spray_radius: f.art?.[1] ?? 7, direction: f.art?.[2] ?? 0 }),
  sumi_e: (f) => ({ kind: 'sumi_e', stroke_width: f.art?.[0] ?? 10, stroke_pressure: f.art?.[1] ?? 2, contrast: f.art?.[2] ?? 16 }),
  colored_pencil: (f) => ({
    kind: 'colored_pencil',
    pencil_width: f.art?.[0] ?? 4,
    stroke_pressure: f.art?.[1] ?? 8,
    paper_brightness: f.art?.[2] ?? 25,
    background: f.background ?? WHITE,
  }),
  fresco: (f) => ({ kind: 'fresco', brush_size: f.art?.[0] ?? 2, brush_detail: f.art?.[1] ?? 8, texture: f.art?.[2] ?? 1 }),
  rough_pastels: (f) => ({ kind: 'rough_pastels', stroke_length: f.art?.[0] ?? 6, stroke_detail: f.art?.[1] ?? 4, relief: f.art?.[2] ?? 20 }),
  smudge_stick: (f) => ({ kind: 'smudge_stick', stroke_length: f.art?.[0] ?? 2, highlight_area: f.art?.[1] ?? 0, intensity: f.art?.[2] ?? 10 }),
  underpainting: (f) => ({ kind: 'underpainting', brush_size: f.art?.[0] ?? 6, texture_coverage: f.art?.[1] ?? 16, relief: f.art?.[2] ?? 4 }),
  texturizer: (f) => ({ kind: 'texturizer', scaling: f.art?.[0] ?? 100, relief: f.art?.[1] ?? 4, texture: f.art?.[2] ?? 2 }),
  grain: (f) => ({ kind: 'grain', intensity: f.art?.[0] ?? 40, contrast: f.art?.[1] ?? 50 }),
  smart_blur: (f) => {
    const b = f.smartBlur ?? { threshold: 25, quality: 'high', mode: 'normal' }
    return { kind: 'smart_blur', radius: f.radius, threshold: b.threshold, quality: b.quality, mode: b.mode }
  },
  color_lookup: (f) => {
    const lut = f.lut
    if (!lut) return { kind: 'color_lookup', size: 2, table: [0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1, 1, 1, 1] }
    return { kind: 'color_lookup', size: lut.size, table: lut.table, domain_min: lut.min, domain_max: lut.max }
  },
  facet: () => ({ kind: 'facet' }),
  fragment: () => ({ kind: 'fragment' }),
  mezzotint: (f) => ({ kind: 'mezzotint', type: f.mezzotint ?? 'fine_dots', seed: f.seed ?? 0 }),
  lens_blur: (f) => {
    const l = f.lensBlur ?? {
      depth: 'none',
      focal: 0,
      invert: false,
      blades: 6,
      radius: 15,
      curvature: 0,
      rotation: 0,
      brightness: 0,
      threshold: 255,
      noise: 0,
    }
    return { kind: 'lens_blur', ...l }
  },
  radial_blur: (f) => {
    const r = f.radial ?? { amount: 10, method: 'spin', quality: 'good', x: 0.5, y: 0.5 }
    return { kind: 'radial_blur', amount: r.amount, method: r.method, quality: r.quality, center_x: r.x, center_y: r.y }
  },
  ink_outlines: (f) => ({ kind: 'ink_outlines', stroke_length: f.art?.[0] ?? 4, dark: f.art?.[1] ?? 20, light: f.art?.[2] ?? 10 }),
  glowing_edges: (f) => ({ kind: 'glowing_edges', width: f.art?.[0] ?? 2, brightness: f.art?.[1] ?? 6, smoothness: f.art?.[2] ?? 5 }),
  oil_paint: (f) => ({
    kind: 'oil_paint',
    stylization: f.oil?.stylization ?? 2.5,
    cleanliness: f.oil?.cleanliness ?? 5,
    shine: f.oil?.shine ?? 1,
    angle: f.oil?.angle ?? -60,
  }),
  reduce_noise: (f) => ({
    kind: 'reduce_noise',
    strength: f.denoise?.strength ?? 6,
    preserve: round(f.denoise?.preserve ?? 60),
    color: round(f.denoise?.color ?? 45),
    sharpen: round(f.denoise?.sharpen ?? 25),
  }),
  field_blur: (f) => ({
    kind: 'field_blur',
    pins: (f.blurPins ?? []).map((p) => [p.x, p.y, Math.round(p.blur)] as [number, number, number]),
  }),
  iris_blur: (f) => ({
    kind: 'iris_blur',
    x: f.iris?.x ?? 0,
    y: f.iris?.y ?? 0,
    angle: f.iris?.angle ?? 0,
    rx: Math.max(1, f.iris?.rx ?? 100),
    ry: Math.max(1, f.iris?.ry ?? 100),
    focus: Math.min(0.99, Math.max(0, f.iris?.focus ?? 0.5)),
    blur: f.iris?.blur ?? 15,
  }),
  tilt_shift: (f) => ({
    kind: 'tilt_shift',
    x: f.tilt?.x ?? 0,
    y: f.tilt?.y ?? 0,
    angle: f.tilt?.angle ?? 0,
    focus: f.tilt?.focus ?? 100,
    transition: Math.max(1, f.tilt?.transition ?? 100),
    blur: f.tilt?.blur ?? 15,
  }),
  lens_flare: (f) => ({
    kind: 'lens_flare',
    x: f.flare?.x ?? 0,
    y: f.flare?.y ?? 0,
    brightness: round(f.flare?.brightness ?? 100),
    lens: f.flare?.lens ?? 'zoom',
  }),
  shadows_highlights: (f) => ({
    kind: 'shadows_highlights',
    shadows_amount: f.shadows?.amount ?? 35,
    shadows_tone: f.shadows?.tone ?? 50,
    shadows_radius: f.shadows?.radius ?? 30,
    highlights_amount: f.highlights?.amount ?? 0,
    highlights_tone: f.highlights?.tone ?? 50,
    highlights_radius: f.highlights?.radius ?? 30,
  }),
  surface_blur: (f) => ({ kind: 'surface_blur', radius: round(f.radius), threshold: round(f.threshold ?? 15) }),
  diffuse: () => ({ kind: 'diffuse' }),
  wind: (f) => ({ kind: 'wind', method: f.windMethod ?? 'wind', direction: f.windFrom ?? 'right' }),
  offset: (f) => ({ kind: 'offset', horizontal: round(f.offsetX ?? 0), vertical: round(f.offsetY ?? 0), undefined: f.undefinedAreas ?? 'wrap' }),
  dust_scratches: (f) => ({ kind: 'dust_scratches', radius: round(f.radius), threshold: round(f.threshold ?? 0) }),
  trace_contour: (f) => ({ kind: 'trace_contour', level: round(f.threshold ?? 128), edge: f.edge ?? 'lower' }),
  tiles: (f) => ({ kind: 'tiles', count: round(f.tileCount ?? 10), max_offset: round(f.maxOffset ?? 10), background: f.background ?? WHITE }),
  custom: (f) => ({ kind: 'custom', kernel: (f.kernel ?? []).map((v) => round(v)), scale: round(f.scale ?? 1), offset: round(f.offset ?? 0) }),
  fibers: (f) => ({ kind: 'fibers', variance: round(f.variance ?? 16), strength: round(f.strength ?? 4), seed: f.seed ?? 0, foreground: f.foreground ?? BLACK, background: f.background ?? WHITE }),
  despeckle: () => ({ kind: 'despeckle' }),
  hsb_hsl: (f) => ({ kind: 'hsb_hsl', mode: f.hsMode ?? 'hsb' }),
}

export function filterArgs(filter: FilterPreview): FilterArgs {
  if (filter.kind === 'warp') throw new Error('Warp commits with layer.warp, not filter.apply')
  if (filter.kind === 'field') throw new Error('Puppet Warp commits with filter.liquify, not filter.apply')
  return FILTER_ARGS[filter.kind](filter)
}

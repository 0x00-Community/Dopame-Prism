import type { OpArgs } from './ops.ts'
import { EFFECTS, type Effect } from './filterGallery.ts'
import { galleryArgs } from './galleryArt.ts'
import type { FilterPreview } from './types.ts'

type FilterArgs = OpArgs['filter.apply']

const WHITE: [number, number, number] = [255, 255, 255]

const BLACK: [number, number, number] = [0, 0, 0]
const round = Math.round

type ArgsOf = (f: FilterPreview) => FilterArgs

const galleryEntry = (e: Effect): [Effect, ArgsOf] => [e, (f) => galleryArgs(e, f) as unknown as FilterArgs]
const GALLERY_ARGS = Object.fromEntries(EFFECTS.map((e) => galleryEntry(e.id))) as Record<Effect, ArgsOf>

const FILTER_ARGS: { readonly [K in Exclude<FilterPreview['kind'], 'warp' | 'field'>]: (f: FilterPreview) => FilterArgs } = {
  ...GALLERY_ARGS,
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

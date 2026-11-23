import { store } from '../store.ts'
import { recordStep } from '../macroStore.ts'
import { op, type OpArgs } from '../ops.ts'
import type { FilterPreview, Snapshot } from '../types.ts'
import { viewport, guarded } from './internal.ts'
import { guardLayer } from './guard.ts'

const FILTER_LABELS: Record<FilterPreview['kind'], string> = {
  gaussian_blur: 'Gaussian Blur',
  unsharp_mask: 'Unsharp Mask', add_noise: 'Add Noise', box_blur: 'Box Blur', motion_blur: 'Motion Blur',
  high_pass: 'High Pass', minimum: 'Minimum', maximum: 'Maximum', emboss: 'Emboss', find_edges: 'Find Edges',
  twirl: 'Twirl', pinch: 'Pinch', spherize: 'Spherize', polar: 'Polar Coordinates', ripple: 'Ripple',
  clouds: 'Clouds', difference_clouds: 'Difference Clouds', mosaic: 'Mosaic', solarize: 'Solarize', wave: 'Wave', zigzag: 'ZigZag', crystallize: 'Crystallize', pointillize: 'Pointillize',
  blur: 'Blur', blur_more: 'Blur More', sharpen: 'Sharpen', sharpen_more: 'Sharpen More', average: 'Average', median: 'Median', diffuse: 'Diffuse', wind: 'Wind', offset: 'Offset', dust_scratches: 'Dust & Scratches', trace_contour: 'Trace Contour', tiles: 'Tiles', custom: 'Custom', fibers: 'Fibers', despeckle: 'Despeckle', hsb_hsl: 'HSB/HSL' }

export function previewFilter(filter: FilterPreview | null): void {
  const doc = store.doc
  if (!doc) return
  doc.display.setFilter(filter && !doc.maskTarget ? doc.activeLayerId : null, filter ? withDistortBox(doc.snapshot, filter) : null)
  viewport.invalidate()
}

// Distort filters work inside the selection's bounds (or the canvas), as the worker
// does; the preview needs that box and the canvas size.
function withDistortBox(snap: Snapshot, filter: FilterPreview): FilterPreview {
  if (['mosaic', 'crystallize', 'pointillize', 'blur', 'blur_more', 'sharpen', 'sharpen_more', 'despeckle', 'median', 'dust_scratches', 'diffuse', 'wind', 'offset', 'trace_contour', 'tiles', 'custom'].includes(filter.kind)) return { ...filter, canvas: { w: snap.width, h: snap.height } }
  if (!['twirl', 'pinch', 'spherize', 'polar', 'ripple', 'wave', 'zigzag'].includes(filter.kind)) return filter
  const canvas = { x: 0, y: 0, w: snap.width, h: snap.height }
  const sel = snap.selection?.bounds
  let box = canvas
  if (sel) {
    const x0 = Math.max(0, sel.x)
    const y0 = Math.max(0, sel.y)
    const x1 = Math.min(snap.width, sel.x + sel.w)
    const y1 = Math.min(snap.height, sel.y + sel.h)
    if (x1 > x0 && y1 > y0) box = { x: x0, y: y0, w: x1 - x0, h: y1 - y0 }
  }
  return { ...filter, box, canvas: { w: snap.width, h: snap.height } }
}

export function applyFilter(filter: FilterPreview): void {
  const doc = store.doc
  if (!doc) return
  const clear = () => {
    doc.display.setFilter(null, null)
    viewport.invalidate()
  }
  const layer = guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', mask: 'Filters on layer masks are not supported yet.', locks: { verb: 'complete the command', refuse: ['pixels'] } })
  if (!layer) return clear()
  const args: OpArgs['filter.apply'] =
    filter.kind === 'unsharp_mask'
      ? { kind: 'unsharp_mask', radius: filter.radius, amount: filter.amount ?? 1, threshold: filter.threshold ?? 0 }
      : filter.kind === 'box_blur'
        ? { kind: 'box_blur', radius: Math.round(filter.radius) }
      : filter.kind === 'motion_blur'
        ? { kind: 'motion_blur', angle: filter.angle ?? 0, distance: filter.distance ?? 10 }
      : filter.kind === 'add_noise'
        ? { kind: 'add_noise', amount: filter.amount ?? 0.1, distribution: filter.distribution ?? 'uniform', monochromatic: !!filter.monochromatic, seed: filter.seed ?? 0 }
      : filter.kind === 'high_pass'
        ? { kind: 'high_pass', radius: filter.radius }
      : filter.kind === 'minimum' || filter.kind === 'maximum'
        ? { kind: filter.kind, radius: Math.round(filter.radius) }
      : filter.kind === 'emboss'
        ? { kind: 'emboss', angle: filter.angle ?? 135, height: filter.height ?? 3, amount: filter.amount ?? 1 }
      : filter.kind === 'find_edges'
        ? { kind: 'find_edges' }
      : filter.kind === 'twirl'
        ? { kind: 'twirl', angle: filter.angle ?? 50 }
      : filter.kind === 'pinch' || filter.kind === 'spherize'
        ? { kind: filter.kind, amount: filter.amount ?? 0.5 }
      : filter.kind === 'polar'
        ? { kind: 'polar', mode: filter.mode ?? 'rect_to_polar' }
      : filter.kind === 'ripple'
        ? { kind: 'ripple', amount: filter.amount ?? 1, wavelength: filter.wavelength ?? 16 }
      : filter.kind === 'mosaic'
        ? { kind: 'mosaic', cell: Math.round(filter.cell ?? 8) }
      : filter.kind === 'solarize'
        ? { kind: 'solarize' }
      : filter.kind === 'blur' || filter.kind === 'blur_more' || filter.kind === 'sharpen' || filter.kind === 'sharpen_more' || filter.kind === 'average' || filter.kind === 'despeckle'
        ? { kind: filter.kind }
      : filter.kind === 'diffuse'
        ? { kind: 'diffuse' }
      : filter.kind === 'hsb_hsl'
        ? { kind: 'hsb_hsl', mode: filter.hsMode ?? 'hsb' }
      : filter.kind === 'offset'
        ? { kind: 'offset', horizontal: Math.round(filter.offsetX ?? 0), vertical: Math.round(filter.offsetY ?? 0), undefined: filter.undefinedAreas ?? 'wrap' }
      : filter.kind === 'wind'
        ? { kind: 'wind', method: filter.windMethod ?? 'wind', direction: filter.windFrom ?? 'right' }
      : filter.kind === 'median'
        ? { kind: 'median', radius: Math.round(filter.radius) }
      : filter.kind === 'custom'
        ? { kind: 'custom', kernel: (filter.kernel ?? []).map((v) => Math.round(v)), scale: Math.round(filter.scale ?? 1), offset: Math.round(filter.offset ?? 0) }
      : filter.kind === 'tiles'
        ? { kind: 'tiles', count: Math.round(filter.tileCount ?? 10), max_offset: Math.round(filter.maxOffset ?? 10), background: filter.background ?? [255, 255, 255] }
      : filter.kind === 'trace_contour'
        ? { kind: 'trace_contour', level: Math.round(filter.threshold ?? 128), edge: filter.edge ?? 'lower' }
      : filter.kind === 'dust_scratches'
        ? { kind: 'dust_scratches', radius: Math.round(filter.radius), threshold: Math.round(filter.threshold ?? 0) }
      : filter.kind === 'crystallize'
        ? { kind: 'crystallize', cell: Math.round(filter.cell ?? 10) }
      : filter.kind === 'pointillize'
        ? { kind: 'pointillize', cell: Math.round(filter.cell ?? 8), background: filter.background ?? [255, 255, 255] }
      : filter.kind === 'wave'
        ? { kind: 'wave', wavelength: Math.round(filter.wavelength ?? 40), amplitude: Math.round(filter.amplitude ?? 10), type: filter.waveType ?? 'sine' }
      : filter.kind === 'zigzag'
        ? { kind: 'zigzag', amount: filter.amount ?? 0.1, ridges: Math.round(filter.ridges ?? 5), style: filter.zigStyle ?? 'pond_ripples' }
      : filter.kind === 'fibers'
        ? { kind: 'fibers', variance: Math.round(filter.variance ?? 16), strength: Math.round(filter.strength ?? 4), seed: filter.seed ?? 0, foreground: filter.foreground ?? [0, 0, 0], background: filter.background ?? [255, 255, 255] }
      : filter.kind === 'clouds' || filter.kind === 'difference_clouds'
        ? { kind: filter.kind, seed: filter.seed ?? 0, foreground: filter.foreground ?? [0, 0, 0], background: filter.background ?? [255, 255, 255] }
        : { kind: 'gaussian_blur', radius: filter.radius }
  const label = FILTER_LABELS[filter.kind]
  // The preview box and canvas size are worked out again when the step is played.
  const { box: _box, canvas: _canvas, ...settings } = filter
  recordStep(label, { kind: 'filter', filter: settings })
  const verify = store.state.hud && !doc.snapshot.selection ? doc.display.readFilterPreview() : Promise.resolve(null)
  void guarded(async () => {
    const preview = await verify
    await doc.commit(label, [op('filter.apply', layer.id, args)], { onApply: clear })
    if (preview) await doc.verifyPreview(layer.id, label, preview)
  }).finally(clear)
}

// A filter without a dialog (Clouds, Solarize). With the HUD on, the GPU preview is
// shown briefly first (its pass runs on a later frame) so the result can be checked
// against it.
export function applyFilterNow(filter: FilterPreview): void {
  if (!store.state.hud) return applyFilter(filter)
  previewFilter(filter)
  setTimeout(() => applyFilter(filter), 300)
}

// Filter > Render > Clouds / Difference Clouds: a new seed each time, the current
// foreground and background colours.
export function renderClouds(difference: boolean): void {
  applyFilterNow({
    kind: difference ? 'difference_clouds' : 'clouds',
    radius: 1,
    seed: Math.floor(Math.random() * 2 ** 31),
    foreground: store.state.fg,
    background: store.state.bg,
  })
}

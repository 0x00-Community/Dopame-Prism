import { store } from '../store.ts'
import { recordStep } from '../macroStore.ts'
import { op } from '../ops.ts'
import type { FilterPreview, Snapshot } from '../types.ts'
import { viewport, guarded } from './internal.ts'
import { guardLayer } from './guard.ts'
import { filterArgs } from '../filterArgs.ts'

const FILTER_LABELS: Record<FilterPreview['kind'], string> = {
  gaussian_blur: 'Gaussian Blur',
  unsharp_mask: 'Unsharp Mask', add_noise: 'Add Noise', box_blur: 'Box Blur', motion_blur: 'Motion Blur',
  high_pass: 'High Pass', minimum: 'Minimum', maximum: 'Maximum', emboss: 'Emboss', find_edges: 'Find Edges',
  twirl: 'Twirl', pinch: 'Pinch', spherize: 'Spherize', polar: 'Polar Coordinates', ripple: 'Ripple',
  clouds: 'Clouds', difference_clouds: 'Difference Clouds', mosaic: 'Mosaic', solarize: 'Solarize', wave: 'Wave', zigzag: 'ZigZag', crystallize: 'Crystallize', pointillize: 'Pointillize',
  blur: 'Blur', blur_more: 'Blur More', sharpen: 'Sharpen', sharpen_more: 'Sharpen More', average: 'Average', median: 'Median', diffuse: 'Diffuse', wind: 'Wind', offset: 'Offset', dust_scratches: 'Dust & Scratches', trace_contour: 'Trace Contour', tiles: 'Tiles', custom: 'Custom', fibers: 'Fibers', despeckle: 'Despeckle', hsb_hsl: 'HSB/HSL', warp: 'Warp' }

export function filterLabel(kind: string): string {
  return (FILTER_LABELS as Record<string, string>)[kind] ?? kind
}

export function previewFilter(filter: FilterPreview | null): void {
  const doc = store.doc
  if (!doc) return
  const smart = doc.activeLayer?.kind === 'smart' && !doc.maskTarget
  const params = filter ? withDistortBox(doc.snapshot, filter, !smart) : null
  doc.display.setFilter(filter && !doc.maskTarget ? doc.activeLayerId : null, params && smart ? { ...params, whole: true } : params)
  viewport.invalidate()
}

function withDistortBox(snap: Snapshot, filter: FilterPreview, useSelection = true): FilterPreview {
  if (['mosaic', 'crystallize', 'pointillize', 'blur', 'blur_more', 'sharpen', 'sharpen_more', 'despeckle', 'median', 'dust_scratches', 'diffuse', 'wind', 'offset', 'trace_contour', 'tiles', 'custom'].includes(filter.kind)) return { ...filter, canvas: { w: snap.width, h: snap.height } }
  if (!['twirl', 'pinch', 'spherize', 'polar', 'ripple', 'wave', 'zigzag'].includes(filter.kind)) return filter
  const canvas = { x: 0, y: 0, w: snap.width, h: snap.height }
  const sel = useSelection ? snap.selection?.bounds : undefined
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
  const args = filterArgs(filter)
  const label = FILTER_LABELS[filter.kind]
  const { box: _box, canvas: _canvas, ...settings } = filter
  recordStep(label, { kind: 'filter', filter: settings })
  const verify = store.state.hud && (!doc.snapshot.selection || layer.kind === 'smart') ? doc.display.readFilterPreview() : Promise.resolve(null)
  void guarded(async () => {
    const preview = await verify
    await doc.commit(label, [op('filter.apply', layer.id, args)], { onApply: clear })
    if (preview) await doc.verifyPreview(layer.id, label, preview)
  }).finally(clear)
}

export function applyFilterNow(filter: FilterPreview): void {
  if (!store.state.hud) return applyFilter(filter)
  previewFilter(filter)
  setTimeout(() => applyFilter(filter), 300)
}

export function renderClouds(difference: boolean): void {
  applyFilterNow({
    kind: difference ? 'difference_clouds' : 'clouds',
    radius: 1,
    seed: Math.floor(Math.random() * 2 ** 31),
    foreground: store.state.fg,
    background: store.state.bg,
  })
}

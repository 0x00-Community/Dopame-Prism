import { store } from '../../state/store.ts'
import { recordStep } from '../../state/presets/macroStore.ts'
import { op } from '../../model/ops.ts'
import type { FilterPreview, FilterUi, Snapshot } from '../../model/types.ts'
import { loadSticky, stickySlots } from '../../state/dialogMemory.ts'
import { guarded } from '../core/internal.ts'
import { docState } from '../core/docState.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'
import { filterArgs } from '../../model/filterArgs.ts'
import type { EditOp, OpArgs } from '../../model/ops.ts'
import { notify } from '../../state/notify.ts'
import { RpcError } from '../../platform/rpc.ts'
import type { DocumentSession } from '../../session/session.ts'

const FILTER_LABELS: Record<FilterPreview['kind'], string> = {
  gaussian_blur: 'Gaussian Blur',
  unsharp_mask: 'Unsharp Mask', add_noise: 'Add Noise', box_blur: 'Box Blur', motion_blur: 'Motion Blur',
  high_pass: 'High Pass', minimum: 'Minimum', maximum: 'Maximum', emboss: 'Emboss', find_edges: 'Find Edges',
  twirl: 'Twirl', pinch: 'Pinch', spherize: 'Spherize', polar: 'Polar Coordinates', ripple: 'Ripple',
  clouds: 'Clouds', difference_clouds: 'Difference Clouds', mosaic: 'Mosaic', solarize: 'Solarize', wave: 'Wave', zigzag: 'ZigZag', crystallize: 'Crystallize', pointillize: 'Pointillize',
  blur: 'Blur', blur_more: 'Blur More', sharpen: 'Sharpen', sharpen_more: 'Sharpen More', average: 'Average', median: 'Median', diffuse: 'Diffuse', wind: 'Wind', offset: 'Offset', dust_scratches: 'Dust & Scratches', trace_contour: 'Trace Contour', tiles: 'Tiles', custom: 'Custom', fibers: 'Fibers', despeckle: 'Despeckle', hsb_hsl: 'HSB/HSL', warp: 'Warp', surface_blur: 'Surface Blur', shadows_highlights: 'Shadows/Highlights', lens_flare: 'Lens Flare', tilt_shift: 'Tilt-Shift', iris_blur: 'Iris Blur', field: 'Puppet Warp', field_blur: 'Field Blur', camera_raw: 'Camera Raw Filter', smart_sharpen: 'Smart Sharpen', reduce_noise: 'Reduce Noise', color_halftone: 'Color Halftone', oil_paint: 'Oil Paint', hdr_toning: 'HDR Toning', lens_correction: 'Lens Correction', cutout: 'Cutout', poster_edges: 'Poster Edges', glowing_edges: 'Glowing Edges', photocopy: 'Photocopy', grain: 'Grain', ink_outlines: 'Ink Outlines', radial_blur: 'Radial Blur', lens_blur: 'Lens Blur', facet: 'Facet', fragment: 'Fragment', mezzotint: 'Mezzotint', smart_blur: 'Smart Blur', glass: 'Glass', ocean_ripple: 'Ocean Ripple', diffuse_glow: 'Diffuse Glow', color_lookup: 'Color Lookup', stamp: 'Stamp', torn_edges: 'Torn Edges', reticulation: 'Reticulation', note_paper: 'Note Paper', film_grain: 'Film Grain', dry_brush: 'Dry Brush', plastic_wrap: 'Plastic Wrap', watercolor: 'Watercolor', accented_edges: 'Accented Edges', dark_strokes: 'Dark Strokes', spatter: 'Spatter', crosshatch: 'Crosshatch', stained_glass: 'Stained Glass', craquelure: 'Craquelure', mosaic_tiles: 'Mosaic Tiles', patchwork: 'Patchwork', charcoal: 'Charcoal', chalk_charcoal: 'Chalk & Charcoal', bas_relief: 'Bas Relief', chrome: 'Chrome', paint_daubs: 'Paint Daubs', palette_knife: 'Palette Knife', sponge: 'Sponge', neon_glow: 'Neon Glow', graphic_pen: 'Graphic Pen', halftone_pattern: 'Halftone Pattern', plaster: 'Plaster', water_paper: 'Water Paper', conte_crayon: 'Conte Crayon', angled_strokes: 'Angled Strokes', sprayed_strokes: 'Sprayed Strokes', sumi_e: 'Sumi-e', colored_pencil: 'Colored Pencil', fresco: 'Fresco', rough_pastels: 'Rough Pastels', smudge_stick: 'Smudge Stick', underpainting: 'Underpainting', texturizer: 'Texturizer', sharpen_edges: 'Sharpen Edges', ntsc_colors: 'NTSC Colors', de_interlace: 'De-Interlace', shear: 'Shear', lighting_effects: 'Lighting Effects', displace: 'Displace', shape_blur: 'Shape Blur', extrude: 'Extrude', tree: 'Tree', picture_frame: 'Picture Frame', flame: 'Flame' }

export function isFilterLabel(label: string): boolean {
  return Object.values(FILTER_LABELS).includes(label)
}

export function filterLabel(kind: string): string {
  return (FILTER_LABELS as Record<string, string>)[kind] ?? kind
}

export const keptFilter = (args: { readonly kind: string }): boolean => args.kind === 'psd_kept'

export function smartFilterLabel(args: { readonly kind: string } & Readonly<Record<string, unknown>>): string {
  if (!keptFilter(args)) return filterLabel(args.kind)
  const name = typeof args.name === 'string' && args.name ? args.name : 'Photoshop Filter'
  return name.replace(/(\.\.\.|…)$/, '')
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
  if (['mosaic', 'crystallize', 'pointillize', 'blur', 'blur_more', 'sharpen', 'sharpen_more', 'despeckle', 'median', 'surface_blur', 'lens_flare', 'dust_scratches', 'diffuse', 'wind', 'offset', 'trace_contour', 'tiles', 'custom'].includes(filter.kind)) return { ...filter, canvas: { w: snap.width, h: snap.height } }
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

export function applyFilter(filter: FilterPreview, given?: FilterUi | null, doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  const dialog = store.state.dialog
  const ui = given !== undefined ? given : dialog ? { dialog, slots: stickySlots(dialog) } : null
  store.set({ lastFilter: { filter, ui } })
  if (store.state.filterEdit) return finishFilterEdit(filter, ui)
  const clear = () => {
    doc.display.setFilter(null, null)
    viewport.invalidate()
  }
  const layer = guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', locks: { verb: 'complete the command', refuse: ['pixels'] } })
  if (!layer) return clear()
  const args = argsFor(doc, filter)
  const label = FILTER_LABELS[filter.kind]
  const { box: _box, canvas: _canvas, ...settings } = filter
  recordStep(label, { kind: 'filter', filter: settings })
  const verify = store.state.hud && (!doc.snapshot.selection || layer.kind === 'smart') ? doc.display.readFilterPreview() : Promise.resolve(null)
  void guarded(async () => {
    const preview = await verify
    const stored = layer.kind === 'smart' && ui ? ({ ...args, ui } as unknown as typeof args) : args
    await doc.commit(label, [op('filter.apply', layer.id, stored)], { onApply: clear, cancellable: true })
    if (preview) await doc.verifyPreview(layer.id, label, preview)
  }).finally(clear)
}

type FilterEdit = NonNullable<typeof store.state.filterEdit>

const previews = docState(() => ({ worker: Promise.resolve() as Promise<unknown>, edit: Promise.resolve() as Promise<unknown>, cancels: 0 }))

export function cancelRunningJob(): boolean {
  const doc = store.doc
  if (!doc?.cancelRunning()) return false
  previews(doc).cancels++
  store.set({ status: 'Cancelled' })
  return true
}

const argsFor = (doc: NonNullable<typeof store.doc>, f: FilterPreview) => ({ ...filterArgs(f), ...(doc.maskTarget ? { channel: doc.filterMaskTarget ? ('filter_mask' as const) : ('mask' as const) } : {}) })

function filterLayer(doc: NonNullable<typeof store.doc>) {
  return guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', locks: { verb: 'complete the command', refuse: ['pixels'] } })
}

export function previewWorkerFilter(filter: FilterPreview | null): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const state = previews(doc)
  const edit = store.state.filterEdit
  if (edit) return previewEdit(doc, edit, () => [op('layer.smart.filter.set', edit.layerId, { index: edit.index, enabled: !!filter, ...(filter ? { args: { ...filterArgs(filter) } } : {}) })])
  doc.cancelRunning()
  state.worker = state.worker
    .then(async () => {
      const layer = filter ? filterLayer(doc) : null
      if (!filter || !layer) return doc.dropPreview()
      const args = argsFor(doc, filter)
      await doc.commitPreview(FILTER_LABELS[filter.kind], [op('filter.apply', layer.id, args)], JSON.stringify(args), { cancellable: true })
    })
    .catch((error: unknown) => {
      if (error instanceof RpcError && error.code === 'CANCELLED') return
      store.set({ status: error instanceof Error ? error.message : String(error) })
    })
  return state.worker
}

export function previewWorkerOp(label: string, edit: EditOp | null, bin?: Uint8Array): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const state = previews(doc)
  state.worker = state.worker
    .then(async () => {
      if (!edit) return doc.dropPreview()
      await doc.commitPreview(label, [edit], JSON.stringify(edit), bin ? { bin } : {})
    })
    .catch((error: unknown) => store.set({ status: error instanceof Error ? error.message : String(error) }))
  return state.worker
}

export function finishWorkerOp(label: string, edit: EditOp, bin?: Uint8Array): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const state = previews(doc)
  state.worker = state.worker
    .then(async () => {
      if (doc.keepPreview(JSON.stringify(edit))) return
      await doc.dropPreview()
      await doc.commit(label, [edit], bin ? { bin } : {})
    })
    .catch((error: unknown) => store.set({ status: error instanceof Error ? error.message : String(error) }))
  return state.worker
}

const stamped = (ui: FilterUi | null, revision: number): FilterUi | null => (ui ? { ...ui, group: revision } : null)

function stackOps(doc: NonNullable<typeof store.doc>, filters: readonly FilterPreview[], given: FilterUi | null) {
  const layer = filterLayer(doc)
  if (!layer) return null
  const ui = stamped(given, doc.snapshot.revision)
  const ops = filters.map((f) => {
    const args = argsFor(doc, f)
    return op('filter.apply', layer.id, layer.kind === 'smart' && ui ? ({ ...args, ui } as unknown as typeof args) : args)
  })
  return { layer, ops, label: filters.length === 1 ? FILTER_LABELS[filters[0]!.kind] : 'Filter Gallery' }
}

export function previewWorkerFilters(filters: readonly FilterPreview[] | null): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const state = previews(doc)
  const edit = store.state.filterEdit
  if (edit) return previewEdit(doc, edit, () => stackEditOps(doc, edit.layerId, edit.index, filters ?? [], null))
  state.worker = state.worker
    .then(async () => {
      const plan = filters && filters.length > 0 ? stackOps(doc, filters, null) : null
      if (!plan) return doc.dropPreview()
      await doc.commitPreview(plan.label, plan.ops, JSON.stringify(plan.ops))
    })
    .catch((error: unknown) => store.set({ status: error instanceof Error ? error.message : String(error) }))
  return state.worker
}

export function finishWorkerFilters(filters: readonly FilterPreview[]): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const state = previews(doc)
  const dialog = store.state.dialog
  const ui = dialog ? { dialog, slots: stickySlots(dialog) } : null
  if (store.state.filterEdit) return finishStackEdit(filters, ui)
  state.worker = state.worker
    .then(async () => {
      const top = filters[filters.length - 1]
      const plain = stackOps(doc, filters, null)
      if (!plain || !top) return doc.dropPreview()
      for (const f of filters) recordStep(FILTER_LABELS[f.kind], { kind: 'filter', filter: f })
      store.set({ lastFilter: { filter: top, ui } })
      if (plain.layer.kind !== 'smart' && doc.keepPreview(JSON.stringify(plain.ops))) return
      await doc.dropPreview()
      const plan = stackOps(doc, filters, ui)!
      await doc.commit(plan.label, plan.ops)
    })
    .catch((error: unknown) => store.set({ status: error instanceof Error ? error.message : String(error) }))
  return state.worker
}

export function finishWorkerFilter(filter: FilterPreview): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const state = previews(doc)
  const dialog = store.state.dialog
  const ui = dialog ? { dialog, slots: stickySlots(dialog) } : null
  const epoch = state.cancels
  state.worker = state.worker.then(async () => {
    const smart = doc.activeLayer?.kind === 'smart'
    if (!smart && doc.keepPreview(JSON.stringify(argsFor(doc, filter)))) {
      store.set({ lastFilter: { filter, ui } })
      recordStep(FILTER_LABELS[filter.kind], { kind: 'filter', filter })
      return
    }
    await doc.dropPreview()
    if (epoch !== state.cancels) return
    applyFilter(filter, ui)
  })
  return state.worker
}

export function editSmartFilter(layerId: string, index: number): void {
  const doc = store.doc
  const node = doc?.layers.find((n) => n.id === layerId)
  const f = node?.smart?.filters?.[index]
  if (!doc || !f) return
  const ui = f.args.ui as FilterUi | undefined
  if (keptFilter(f.args)) {
    notify('refusal', `${smartFilterLabel(f.args)} is a Photoshop smart filter the editor cannot apply; it is kept in the file unchanged.`)
    return
  }
  if (!ui) {
    notify('refusal', `${filterLabel(f.args.kind)} has no settings to edit.`)
    return
  }
  loadSticky(ui.dialog, ui.slots)
  doc.setActive(layerId)
  store.set({ filterEdit: { layerId, index, label: filterLabel(f.args.kind) }, dialog: ui.dialog as NonNullable<typeof store.state.dialog> })
  const state = previews(doc)
  state.edit = state.edit.then(() => guarded(() => doc.commitPreview('Edit Smart Filter', [op('layer.smart.filter.set', layerId, { index, enabled: false })], 'smart-filter-edit')))
}

function finishFilterEdit(filter: FilterPreview, ui: FilterUi | null): void {
  const doc = store.doc
  const edit = store.state.filterEdit
  store.set({ filterEdit: null })
  if (!doc || !edit) return
  const args = { ...filterArgs(filter), ...(ui ? { ui } : {}) }
  const state = previews(doc)
  state.edit = state.edit.then(() =>
    guarded(async () => {
      await doc.dropPreview()
      await doc.commit(`Edit ${edit.label}`, [op('layer.smart.filter.set', edit.layerId, { index: edit.index, enabled: true, args })])
    }).finally(() => {
      doc.display.setFilter(null, null)
      viewport.invalidate()
    }),
  )
}

function stackEditOps(doc: DocumentSession, layerId: string, index: number, filters: readonly FilterPreview[], given: FilterUi | null): EditOp[] | null {
  const list = doc.layers.find((n) => n.id === layerId)?.smart?.filters ?? []
  const ui = stamped(given, doc.snapshot.revision)
  const edited = list[index]
  if (!edited) return null
  const key = JSON.stringify(edited.args.ui ?? null)
  const same = (i: number) => JSON.stringify(list[i]!.args.ui ?? null) === key
  let first = index
  while (first > 0 && same(first - 1)) first--
  let end = index + 1
  while (end < list.length && same(end)) end++
  const ops: EditOp[] = []
  for (let i = list.length - 1; i >= first; i--) ops.push(op('layer.smart.filter.delete', layerId, { index: i }))
  for (const f of filters) ops.push(op('filter.apply', layerId, { ...filterArgs(f), ...(ui ? { ui } : {}) } as unknown as OpArgs['filter.apply']))
  list.slice(end).forEach((f, i) => {
    ops.push(op('filter.apply', layerId, f.args as unknown as OpArgs['filter.apply']))
    if (!f.enabled) ops.push(op('layer.smart.filter.set', layerId, { index: first + filters.length + i, enabled: false }))
  })
  return ops
}

function previewEdit(doc: DocumentSession, edit: FilterEdit, build: () => EditOp[] | null): Promise<unknown> {
  const state = previews(doc)
  state.edit = state.edit.then(() =>
    guarded(async () => {
      if (store.state.filterEdit !== edit) return
      await doc.dropPreview()
      const ops = build()
      if (ops) await doc.commitPreview('Edit Smart Filter', ops, JSON.stringify(ops))
    }),
  )
  return state.edit
}

function finishStackEdit(filters: readonly FilterPreview[], ui: FilterUi | null): Promise<unknown> {
  const doc = store.doc
  const edit = store.state.filterEdit
  const top = filters[filters.length - 1]
  store.set({ filterEdit: null, ...(top ? { lastFilter: { filter: top, ui } } : {}) })
  if (!doc || !edit) return Promise.resolve()
  const state = previews(doc)
  state.edit = state.edit.then(() =>
    guarded(async () => {
      await doc.dropPreview()
      const ops = stackEditOps(doc, edit.layerId, edit.index, filters, ui)
      if (ops) await doc.commit(`Edit ${edit.label}`, ops)
    }).finally(() => viewport.invalidate()),
  )
  return state.edit
}

export function cancelFilterEdit(): void {
  const doc = store.doc
  if (!doc || !store.state.filterEdit) return
  store.set({ filterEdit: null })
  const state = previews(doc)
  state.edit = state.edit.then(() => guarded(() => doc.dropPreview()))
}

export function applyLastFilter(): void {
  const last = store.state.lastFilter
  if (!last || !store.doc) return
  applyFilter(last.filter, last.ui)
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

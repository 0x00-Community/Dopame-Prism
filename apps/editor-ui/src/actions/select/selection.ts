import { store, type SelectionMode } from '../../state/store.ts'
import { recordStep } from '../../state/presets/macroStore.ts'
import { op, type EditOp, type OpArgs, type OpName, type SelectionShape } from '../../model/ops.ts'
import type { Rgb } from '../../model/types.ts'
import { lockBlocks, guarded, channelArg, backgroundFill } from '../core/internal.ts'
import { docState } from '../core/docState.ts'
import { viewport } from '../../platform/viewport.ts'
import { guardLayer } from '../core/guard.ts'
import { notify } from '../../state/notify.ts'
import type { SelectMask, SelectMaskStroke } from '../../state/types.ts'
import { DocumentSession } from '../../session/session.ts'
import { displayFactory } from '../../session/displayFactory.ts'
import { adopt } from '../core/view.ts'
import { perf } from '../../platform/perf.ts'

export function moveSelectedPixels(id: string, dx: number, dy: number): Promise<void> {
  const doc = store.doc
  if (!doc || (dx === 0 && dy === 0)) return Promise.resolve()
  const fill = backgroundFill(doc, id)
  return guarded(() => doc.commit('Move', [op('pixels.move', id, fill ? { dx, dy, fill } : { dx, dy })])).then(() => undefined)
}

export function clearSelection(): void {
  const doc = store.doc
  if (!doc) return
  if (lockBlocks(doc, ['pixels', 'transparent'], 'complete the Clear command')) return
  if (doc.maskTarget || doc.channelTarget) {
    void guarded(() => doc.commit('Clear', [op('fill.apply', doc.activeLayerId, { color: [...store.state.bg, 255], ...channelArg(doc) })]))
    return
  }
  void guarded(() => doc.commit('Clear', [op('pixels.clear', doc.activeLayerId, {})]))
}

export function selectionOp<K extends OpName>(label: string, name: K, args: OpArgs[K], target = '', doc: DocumentSession | null = store.doc): Promise<void> {
  if (!doc) return Promise.resolve()
  return guarded(() => doc.commit(label, [op(name, target, args)])).then(() => viewport.invalidate())
}

export function selectShape(label: string, shape: SelectionShape, mode: SelectionMode): Promise<void> {
  const { feather, antialias } = store.state.select
  return selectionOp(label, 'selection.set', { mode, shape, antialias, feather })
}

export function finishPolygon(): void {
  const draft = store.state.draft
  if (draft?.kind !== 'polygon') return
  if (draft.points.length < 6) {
    store.set({ draft: null })
    return
  }
  store.set({ draft: { ...draft, cursor: null, live: [] } })
  void selectShape(draft.magnetic ? 'Magnetic Lasso' : 'Polygonal Lasso', { kind: 'polygon', points: draft.points }, draft.mode).finally(() =>
    store.set({ draft: null }),
  )
}

export function cancelDraft(): void {
  if (store.state.draft) store.set({ draft: null })
  viewport.invalidate()
}

export function selectAll(doc: DocumentSession | null = store.doc): void {
  if (doc) recordStep('Select All', { kind: 'select', command: 'all' })
  selectionOp('Select All', 'selection.set', { mode: 'replace', shape: { kind: 'all' }, antialias: false, feather: 0 }, '', doc)
}

export function deselect(doc: DocumentSession | null = store.doc): void {
  if (!doc?.selection) return
  recordStep('Deselect', { kind: 'select', command: 'deselect' })
  selectionOp('Deselect', 'selection.clear', {}, '', doc)
}

export type ModifyKind = 'expand' | 'contract' | 'border' | 'smooth'
export const MODIFY_LABELS: Record<ModifyKind, { title: string; field: string; max: number }> = {
  border: { title: 'Border Selection', field: 'Width:', max: 200 },
  smooth: { title: 'Smooth Selection', field: 'Sample Radius:', max: 500 },
  expand: { title: 'Expand Selection', field: 'Expand By:', max: 500 },
  contract: { title: 'Contract Selection', field: 'Contract By:', max: 500 },
}

export function modifySelection(kind: ModifyKind, radius: number): void {
  if (!store.doc?.selection) return
  const label = { border: 'Border', smooth: 'Smooth', expand: 'Expand', contract: 'Contract' }[kind]
  void selectionOp(label, 'selection.modify', { kind, radius }).then(() => {
    if (store.doc && !store.doc.selection) notify('refusal', 'No pixels are selected.')
  })
}

export function strokeSelection(width: number, color: Rgb, location: 'inside' | 'center' | 'outside', opacity: number): void {
  const doc = store.doc
  if (!doc?.selection) return
  const layer = guardLayer(doc, { group: 'complete the Stroke command', text: 'stroking it', locks: { verb: 'complete the Stroke command', refuse: ['pixels'] }, mask: 'Stroke does not work on a layer mask yet.' })
  if (!layer) return
  void guarded(() => doc.commit('Stroke', [op('stroke.selection', layer.id, { width, color: [...color], location, opacity })]))
}

export type ColorRangeKind = 'sampled' | 'highlights' | 'midtones' | 'shadows'

export function colorRangeValue(kind: ColorRangeKind, colors: ReadonlyArray<readonly [number, number, number]>, fuzziness: number, r: number, g: number, b: number): number {
  const clamp = (v: number) => Math.min(1, Math.max(0, v))
  if (kind !== 'sampled') {
    const y = (299 * r + 587 * g + 114 * b) / 1000
    if (kind === 'shadows') return clamp((128 - y) / 64)
    if (kind === 'highlights') return clamp((y - 128) / 64)
    return clamp(1 - (Math.abs(y - 128) - 32) / 32)
  }
  let best = Infinity
  for (const c of colors) best = Math.min(best, Math.hypot(r - c[0], g - c[1], b - c[2]))
  if (fuzziness <= 0) return best === 0 ? 1 : 0
  return clamp((fuzziness - best) / (fuzziness / 2))
}

export function sampleColorRange(x: number, y: number, add: boolean): void {
  const doc = store.doc
  if (!doc || x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return
  void doc.sampleComposite(Math.floor(x), Math.floor(y)).then((px) => {
    const c: readonly [number, number, number] = [px[0]!, px[1]!, px[2]!]
    store.set((s) => ({ colorSamples: add ? [...s.colorSamples, c].slice(-32) : [c] }))
  })
}

export function colorRange(kind: ColorRangeKind, fuzziness: number, mode: SelectionMode): void {
  const doc = store.doc
  if (!doc) return
  const colors = store.state.colorSamples
  if (kind === 'sampled' && colors.length === 0) return
  void selectionOp('Color Range', 'selection.color_range', kind === 'sampled' ? { colors, fuzziness, mode } : { range: kind, mode }).then(() => {
    if (store.doc && !store.doc.selection) notify('refusal', 'No pixels are selected.')
  })
}

export function reselect(): void {
  if (store.doc?.canReselect) selectionOp('Reselect', 'selection.reselect', {})
}

export function toggleQuickMask(): void {
  const doc = store.doc
  if (!doc) return
  if (!doc.quickMask) {
    void selectionOp('Quick Mask', 'quickmask.enter', store.state.quickMaskOptions)
    return
  }
  void selectionOp('Clear Quick Mask', 'quickmask.exit', {}).then(() => {
    if (store.doc === doc && !doc.quickMask && !doc.selection) notify('refusal', 'No pixels are selected.')
  })
}

export function saveSelection(target: { name: string } | { channel: string; mode: SelectionMode }): void {
  const doc = store.doc
  if (!doc || !doc.selection) return
  const args = 'name' in target ? (target.name ? { name: target.name } : {}) : { channel_id: target.channel, mode: target.mode }
  void selectionOp('Save Selection', 'channel.save', args)
}

export function loadSelection(channel: string, mode: SelectionMode = 'replace', invert = false): void {
  void selectionOp('Load Selection', 'selection.load', { channel_id: channel, mode, ...(invert ? { invert } : {}) })
}

export function renameChannel(channel: string, name: string): void {
  const doc = store.doc
  const old = doc?.channels.find((c) => c.id === channel)
  if (!doc || !old || !name || old.name === name) return
  void selectionOp('Channel Properties', 'channel.rename', { channel_id: channel, name })
}

function addChannel(label: string, operation: EditOp): void {
  const doc = store.doc
  if (!doc) return
  const before = new Set(doc.channels.map((c) => c.id))
  void guarded(() => doc.commit(label, [operation])).then(() => {
    const made = doc.channels.find((c) => !before.has(c.id) && !c.quick_mask)
    if (made) doc.setChannelTarget(made.id)
    viewport.invalidate()
  })
}

export function newChannel(): void {
  addChannel('New Channel', op('channel.create', '', {}))
}

export function duplicateChannel(channel: string): void {
  addChannel('Duplicate Channel', op('channel.duplicate', '', { channel_id: channel }))
}

export function setChannelOptions(channel: string, options: OpArgs['channel.options'] extends infer A ? Omit<A, 'channel_id'> : never): void {
  void selectionOp('Channel Options', 'channel.options', { channel_id: channel, ...options })
}

export function openChannelOptions(channel: string): void {
  store.set({ dialog: 'channelOptions', channelOptionsFor: channel })
}

export function deleteChannel(channel: string): void {
  void selectionOp('Delete Channel', 'channel.delete', { channel_id: channel })
}

export function invertSelection(doc: DocumentSession | null = store.doc): void {
  if (!doc) return
  recordStep('Select Inverse', { kind: 'select', command: 'inverse' })
  selectionOp('Select Inverse', 'selection.invert', {}, '', doc)
}

export function featherSelection(radius: number, doc: DocumentSession | null = store.doc): void {
  if (!doc?.selection || radius <= 0) return
  recordStep('Feather', { kind: 'feather', radius })
  selectionOp('Feather', 'selection.feather', { radius }, '', doc)
}

export function translateSelection(dx: number, dy: number): Promise<void> {
  if (!store.doc?.selection || (dx === 0 && dy === 0)) return Promise.resolve()
  return selectionOp('Move Selection', 'selection.translate', { dx, dy })
}

export function magicWand(x: number, y: number, mode: SelectionMode): void {
  const doc = store.doc
  if (!doc || x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return
  const { tolerance, contiguous, allLayers } = store.state.wand
  selectionOp('Magic Wand', 'selection.wand', { x, y, tolerance, contiguous, sample: allLayers ? 'composite' : 'layer', mode }, doc.activeLayerId)
}

export function selectLayerPixels(layerId: string, mode: SelectionMode = 'replace'): void {
  selectionOp('Load Selection', 'selection.from_alpha', { mode }, layerId)
}

export function quickSelect(dabs: readonly number[], size: number, mode: 'replace' | 'add' | 'subtract' | 'intersect', first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const { allLayers, enhanceEdge } = store.state.wand
  const sample: 'layer' | 'composite' = allLayers ? 'composite' : 'layer'
  const args: OpArgs['selection.quick'] = enhanceEdge === true ? { size, dabs, mode, sample, enhance_edge: true } : { size, dabs, mode, sample }
  return guarded(() => doc.commit('Quick Selection', [op('selection.quick', doc.activeLayerId, args)], { amend: !first })).then(() => viewport.invalidate())
}

function timedSelection<K extends 'selection.object' | 'selection.subject'>(label: string, span: string, name: K, args: OpArgs[K]): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const t0 = performance.now()
  const before = doc.snapshot.selection?.generation ?? -1
  return guarded(() => doc.commit(label, [op(name, doc.activeLayerId, args)])).then(() => {
    viewport.invalidate()
    const after = doc.snapshot.selection
    const found = args.mode === 'replace' ? !!after && after.bounds.w > 0 : (after?.generation ?? -1) !== before
    if (!found) notify('info', name === 'selection.subject' ? 'Select Subject found no subject.' : 'Object Selection found no object in the region.')
    const applied = performance.now() - t0
    requestAnimationFrame(() => perf.span('gesture', span, performance.now() - t0, { applied: +applied.toFixed(1) }))
  })
}

export function selectObject(shape: SelectionShape, mode: SelectionMode): Promise<void> {
  const { allLayers } = store.state.wand
  const { hardEdge, objectSubtract } = store.state.objectSel
  const args: OpArgs['selection.object'] = { shape, mode, sample: allLayers ? 'composite' : 'layer', hard_edge: hardEdge, object_subtract: objectSubtract }
  return timedSelection('Object Selection', 'object-selection', 'selection.object', args)
}

export function selectSubject(mode: SelectionMode = 'replace'): Promise<void> {
  const { allLayers } = store.state.wand
  const hardEdge = store.state.tool === 'objectSelection' && store.state.objectSel.hardEdge
  return timedSelection('Select Subject', 'select-subject', 'selection.subject', { mode, sample: allLayers ? 'composite' : 'layer', hard_edge: hardEdge })
}

export function growSelection(similar: boolean): void {
  const doc = store.doc
  if (!doc || !doc.selection) return
  const { tolerance, allLayers } = store.state.wand
  const args: OpArgs['selection.grow'] = { tolerance, similar, sample: allLayers ? 'composite' : 'layer' }
  void guarded(() => doc.commit(similar ? 'Similar' : 'Grow', [op('selection.grow', doc.activeLayerId, args)])).finally(() => viewport.invalidate())
}

export interface RefineSettings {
  readonly radius: number
  readonly smartRadius: boolean
  readonly smooth: number
  readonly feather: number
  readonly contrast: number
  readonly shift: number
  readonly decontaminate: number
}

export type RefineOutput = 'selection' | 'layer_mask' | 'new_layer' | 'new_layer_mask' | 'new_document' | 'new_document_mask'

export interface RefineView {
  readonly showEdge: boolean
  readonly showOriginal: boolean
}

function refineArgs(settings: RefineSettings, output: OpArgs['selection.refine']['output'], strokes: readonly SelectMaskStroke[]): OpArgs['selection.refine'] {
  const { radius, smartRadius, smooth, feather, contrast, shift, decontaminate } = settings
  const toLayer = output === 'new_layer' || output === 'new_layer_mask'
  return {
    radius,
    smooth,
    feather,
    contrast,
    shift,
    output,
    ...(smartRadius && radius > 0 ? { smart_radius: true } : {}),
    ...(toLayer && decontaminate > 0 ? { decontaminate } : {}),
    ...(strokes.length > 0 ? { strokes } : {}),
  }
}

function refineIdle(settings: RefineSettings, strokes: readonly SelectMaskStroke[]): boolean {
  return settings.radius === 0 && settings.smooth === 0 && settings.feather === 0 && settings.contrast === 0 && settings.shift === 0 && strokes.length === 0
}

const refine = docState(() => ({ chain: Promise.resolve() as Promise<unknown> }))

function refineFailed(error: unknown): void {
  store.set({ status: `Select and Mask: ${error instanceof Error ? error.message : String(error)}` })
}

export function previewRefine(settings: RefineSettings, view: RefineView = { showEdge: false, showOriginal: false }): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const strokes = store.state.selectMask?.strokes ?? []
  const state = refine(doc)
  state.chain = state.chain
    .then(async () => {
      if (view.showOriginal || (refineIdle(settings, strokes) && !view.showEdge)) return doc.dropPreview()
      const args = { ...refineArgs(settings, 'selection', strokes), ...(view.showEdge ? { show_edge: true } : {}) }
      await doc.commitPreview('Select and Mask', [op('selection.refine', '', args)], JSON.stringify(args), { cancellable: true })
    })
    .catch(refineFailed)
    .finally(() => {
      const sm = store.state.selectMask
      if (sm?.pending && sm.strokes.length === strokes.length) store.set({ selectMask: { ...sm, pending: null } })
    })
  return state.chain
}

export function finishRefine(settings: RefineSettings, output: RefineOutput): Promise<unknown> {
  const doc = store.doc
  const strokes = store.state.selectMask?.strokes ?? []
  store.set({ selectionView: 0, selectMask: null })
  if (!doc) return Promise.resolve()
  const layer = doc.activeLayer
  const state = refine(doc)
  state.chain = state.chain
    .then(async () => {
      if (output === 'new_document' || output === 'new_document_mask') {
        await doc.dropPreview()
        if (!layer) return
        const args = refineArgs(settings, output === 'new_document' ? 'new_layer' : 'new_layer_mask', strokes)
        await refineToDocument(doc, layer.id, layer.name, args)
        return
      }
      const args = refineArgs(settings, output, strokes)
      if (output === 'selection' && doc.keepPreview(JSON.stringify(args))) return
      await doc.dropPreview()
      await doc.commit('Select and Mask', [op('selection.refine', doc.activeLayerId, args)], { cancellable: true })
    })
    .catch(refineFailed)
  return state.chain
}

async function refineToDocument(doc: NonNullable<typeof store.doc>, layerId: string, name: string, args: OpArgs['selection.refine']): Promise<void> {
  const copy = await DocumentSession.duplicate(displayFactory(), doc, `${doc.snapshot.name} copy`)
  const before = new Set(copy.layers.map((l) => l.id))
  await copy.commit('Select and Mask', [op('selection.refine', layerId, { ...args, name })])
  const made = copy.layers.find((l) => !before.has(l.id))
  if (made) {
    const keep = new Set<string>([made.id])
    for (let at: string | null = made.parent_id; at; at = copy.layers.find((l) => l.id === at)?.parent_id ?? null) keep.add(at)
    const drop = copy.layers.filter((l) => !keep.has(l.id) && (l.parent_id === null || keep.has(l.parent_id)))
    if (drop.length > 0) await copy.commit('Delete Layers', drop.map((l) => op('layer.delete', l.id, {})))
  }
  adopt(copy)
}

export function cancelRefine(): Promise<unknown> {
  const doc = store.doc
  store.set({ selectionView: 0, selectMask: null })
  if (!doc) return Promise.resolve()
  const state = refine(doc)
  state.chain = state.chain.then(() => doc.dropPreview())
  return state.chain
}

export function setSelectMask(patch: Partial<SelectMask> | null): void {
  if (patch === null) return store.set({ selectMask: null })
  store.set((s) => ({ selectMask: { tool: 'refine', mode: 'add', size: 60, strokes: [], live: null, pending: null, ...s.selectMask, ...patch } }))
}

export function undoSelectMaskStroke(): boolean {
  const sm = store.state.selectMask
  if (!sm || sm.strokes.length === 0) return false
  store.set({ selectMask: { ...sm, strokes: sm.strokes.slice(0, -1) } })
  return true
}

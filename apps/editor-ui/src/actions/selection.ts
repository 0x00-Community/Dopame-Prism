import { store, type SelectionMode } from '../state/store.ts'
import { recordStep } from '../state/presets/macroStore.ts'
import { op, type EditOp, type OpArgs, type OpName, type SelectionShape } from '../model/ops.ts'
import type { Rgb } from '../model/types.ts'
import { viewport, lockBlocks, guarded, channelArg, backgroundFill } from './internal.ts'
import { guardLayer } from './guard.ts'
import { notify } from '../state/notify.ts'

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

export function selectionOp<K extends OpName>(label: string, name: K, args: OpArgs[K], target = ''): Promise<void> {
  const doc = store.doc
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

export function selectAll(): void {
  if (store.doc) recordStep('Select All', { kind: 'select', command: 'all' })
  selectionOp('Select All', 'selection.set', { mode: 'replace', shape: { kind: 'all' }, antialias: false, feather: 0 })
}

export function deselect(): void {
  if (!store.doc?.selection) return
  recordStep('Deselect', { kind: 'select', command: 'deselect' })
  selectionOp('Deselect', 'selection.clear', {})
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

export function invertSelection(): void {
  if (!store.doc) return
  recordStep('Select Inverse', { kind: 'select', command: 'inverse' })
  selectionOp('Select Inverse', 'selection.invert', {})
}

export function featherSelection(radius: number): void {
  if (!store.doc?.selection || radius <= 0) return
  recordStep('Feather', { kind: 'feather', radius })
  selectionOp('Feather', 'selection.feather', { radius })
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

export function growSelection(similar: boolean): void {
  const doc = store.doc
  if (!doc || !doc.selection) return
  const { tolerance, allLayers } = store.state.wand
  const args: OpArgs['selection.grow'] = { tolerance, similar, sample: allLayers ? 'composite' : 'layer' }
  void guarded(() => doc.commit(similar ? 'Similar' : 'Grow', [op('selection.grow', doc.activeLayerId, args)])).finally(() => viewport.invalidate())
}

export interface RefineSettings {
  readonly radius: number
  readonly smooth: number
  readonly feather: number
  readonly contrast: number
  readonly shift: number
}

let refineChain: Promise<unknown> = Promise.resolve()

export function previewRefine(settings: RefineSettings): Promise<unknown> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  refineChain = refineChain
    .then(async () => {
      if (!Object.values(settings).some((v) => v !== 0)) return doc.dropPreview()
      await doc.commitPreview('Select and Mask', [op('selection.refine', '', { ...settings, output: 'selection' })], 'refine')
    })
    .catch((error: unknown) => store.set({ status: `Select and Mask: ${error instanceof Error ? error.message : String(error)}` }))
  return refineChain
}

export function finishRefine(settings: RefineSettings, output: 'selection' | 'layer_mask'): Promise<unknown> {
  const doc = store.doc
  store.set({ selectionView: 0 })
  if (!doc) return Promise.resolve()
  refineChain = refineChain
    .then(async () => {
      if (output === 'selection' && doc.keepPreview('refine')) return
      await doc.dropPreview()
      await doc.commit('Select and Mask', [op('selection.refine', doc.activeLayerId, { ...settings, output })])
    })
    .catch((error: unknown) => store.set({ status: `Select and Mask: ${error instanceof Error ? error.message : String(error)}` }))
  return refineChain
}

export function cancelRefine(): Promise<unknown> {
  const doc = store.doc
  store.set({ selectionView: 0 })
  if (!doc) return Promise.resolve()
  refineChain = refineChain.then(() => doc.dropPreview())
  return refineChain
}

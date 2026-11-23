import { CpuDisplay } from '../cpu/display.ts'
import { DocGpu } from '../gpu/engine.ts'
import { intersect } from './rect.ts'
import { forward, invert, type Affine, type TransformParts } from '../tools/affine.ts'
import { displayInverse, homography, isAffine, rectQuad, toAffine, type Homography, type Quad, type QuadMode } from '../tools/projective.ts'
import { fontString, render, type TextSpec } from '../tools/text.ts'
import { downloadAsset, releaseAsset, uploadFile } from './assets.ts'
import type { DisplayFactory } from './display.ts'
import { perf } from './perf.ts'
import { ADJUST_LABELS, adjustArgs, defaultAdjustment } from './adjustments.ts'
import { effectiveLocks, isAdjustment, isGroup, NO_LOCKS, ownsPixels, positionLocked, QUICK_MASK_LAYER } from './layerTree.ts'
import { hasEffects, type StylePage } from './styles.ts'
import { corner, deleteAnchor, flatten, pathOf, roundAnchor, smooth } from './paths.ts'
import { DabPath } from '../tools/dabs.ts'
import { DocumentSession } from './session.ts'
import { store, type SelectionMode, type ToolId } from './store.ts'
import { gradientStops } from './gradient.ts'
import { recordStep } from './macroStore.ts'
import { op, type EditOp, type OpArgs, type OpName, type SelectionShape } from './ops.ts'
import type { FillLayerWire, Adjustment, BlendMode, CompatReport, ExportFormat, FilterPreview, LayerNode, LayerStyleSpec, LockName, Rect, Rgb, Rgba, ShapeKind, ShapeSpecWire, Snapshot, Subpath } from './types.ts'

export const viewport = { width: 1, height: 1, dpr: 1, invalidate: () => {} }

let untitled = 0

function report(error: unknown): void {
  const message = error instanceof Error ? error.message : String(error)
  console.log(`[editor] ${message}`)
  store.set({ status: message })
}

export interface LayerGuard {
  readonly group?: string
  readonly hidden?: string
  readonly text?: string
  readonly mask?: string
  // refuse when any of these locks applies (own or a containing group's); `verb` completes "Could not …"
  readonly locks?: { readonly verb: string; readonly refuse: readonly LockName[] }
}

export function guardLayer(doc: DocumentSession, guard: LayerGuard): LayerNode | null {
  const layer = doc.activeLayer
  if (!layer) return null
  const refuse = (status: string) => {
    store.set({ status })
    return null
  }
  // In Quick Mask mode paint goes to the channel, whatever the layer is.
  if (doc.channelTarget) return guard.mask ? refuse('This command does not work in Quick Mask mode yet.') : layer
  // A group's mask paints like any mask; the group itself has no pixels.
  if (guard.group && isGroup(layer) && !doc.maskTarget) return refuse(`Could not ${guard.group} because the target layer is a group.`)
  if (guard.group && isAdjustment(layer) && !doc.maskTarget) return refuse(`Could not ${guard.group} because the target layer is an adjustment layer.`)
  if (guard.hidden && !layer.visible) return refuse(`Could not ${guard.hidden} because the target layer is hidden.`)
  if (guard.mask && doc.maskTarget) return refuse(guard.mask)
  if (guard.text && layer.kind === 'text' && !doc.maskTarget) return refuse(`This type layer must be rasterized before ${guard.text} (Layer > Rasterize Type).`)
  if (guard.text && layer.kind === 'shape' && !doc.maskTarget) return refuse(`This shape layer must be rasterized before ${guard.text} (Layer > Rasterize Shape).`)
  if (guard.text && layer.kind === 'fill' && !doc.maskTarget) return refuse(`This fill layer must be rasterized before ${guard.text} (Layer > Rasterize Fill Content).`)
  if (guard.locks && lockRefusal(doc, layer.id, guard.locks.refuse)) return refuse(`Could not ${guard.locks.verb} because the layer is locked.`)
  return layer
}

// On the mask only "lock all" applies; on pixels, the listed locks.
function lockRefusal(doc: DocumentSession, id: string, refuse: readonly LockName[]): boolean {
  const locks = effectiveLocks(doc.layers, id)
  if (doc.channelTarget) return false
  if (locks.all) return true
  if (doc.maskTarget) return false
  return refuse.some((k) => (k === 'position' ? positionLocked(doc.layers, id) : locks[k]))
}

// For commands that bypass guardLayer: shows Photoshop's message and returns true when refused.
function lockBlocks(doc: DocumentSession, refuse: readonly LockName[], verb: string): boolean {
  const id = doc.activeLayerId
  if (!id || !lockRefusal(doc, id, refuse)) return false
  store.set({ status: `Could not ${verb} because the layer is locked.` })
  return true
}

function commitLocal(doc: DocumentSession, label: string, ops: EditOp[], layerId: string, mask = false): Promise<void> {
  return doc
    .commit(label, ops, { localLayer: layerId, verify: store.state.hud, localMask: mask })
    .then(() => undefined)
    .catch(async (error: unknown) => {
      report(error)
      await doc.reloadLayers()
    })
}

export interface StrokeCommit {
  readonly tool: 'brush' | 'eraser' | 'clone' | 'heal' | 'spot_heal' | 'dodge' | 'burn' | 'sponge' | 'blur' | 'sharpen' | 'smudge' | 'history'
  readonly source?: { readonly dx: number; readonly dy: number }
  readonly finger?: boolean
  readonly source_step?: number
  readonly range?: 'shadows' | 'midtones' | 'highlights'
  readonly mode?: 'saturate' | 'desaturate'
  readonly color: Rgb
  readonly size: number
  readonly hardness: number
  readonly angle?: number
  readonly roundness?: number
  readonly opacity: number
  readonly flow: number
  readonly clip: Rect | null
  readonly dabs: readonly number[]
}

export function commitStroke(doc: DocumentSession, layerId: string, stroke: StrokeCommit, onMask: boolean): void {
  const labels = { eraser: 'Eraser', clone: 'Clone Stamp', heal: 'Healing Brush', spot_heal: 'Spot Healing Brush', dodge: 'Dodge Tool', burn: 'Burn Tool', sponge: 'Sponge Tool', blur: 'Blur Tool', sharpen: 'Sharpen Tool', smudge: 'Smudge Tool', history: 'History Brush', brush: 'Brush Tool' } as const
  const label = labels[stroke.tool]
  if (doc.channelTarget) {
    const args = { ...stroke, color: [...stroke.color], ...channelArg(doc) }
    void commitLocal(doc, label, [op('stroke.apply', layerId, args)], QUICK_MASK_LAYER, true)
    return
  }
  const args = { ...stroke, color: [...stroke.color], ...(onMask ? ({ channel: 'mask' } as const) : {}) }
  // The Healing Brush previews as a clone and Smudge on the GPU; the worker's pixels replace them.
  if (stroke.tool === 'heal' || stroke.tool === 'spot_heal' || stroke.tool === 'smudge') {
    void guarded(() => doc.commit(label, [op('stroke.apply', layerId, args)]))
    return
  }
  void commitLocal(doc, label, [op('stroke.apply', layerId, args)], layerId, onMask)
}

async function guarded<T>(work: () => Promise<T>): Promise<T | undefined> {
  try {
    return await work()
  } catch (error) {
    report(error)
    return undefined
  }
}

function adopt(doc: DocumentSession): void {
  doc.onRedraw = () => viewport.invalidate()
  store.set((s) => ({ docs: [...s.docs, doc], activeDoc: doc.id, status: '' }))
  fit(doc)
}

export function fit(doc = store.doc): void {
  if (!doc) return
  const margin = 24
  const zoom = Math.min((viewport.width - margin * 2) / doc.snapshot.width, (viewport.height - margin * 2) / doc.snapshot.height, 1)
  setZoom(doc, Math.max(zoom, 0.01))
  doc.view.panX = ((viewport.width - doc.snapshot.width * doc.view.zoom) / 2) * viewport.dpr
  doc.view.panY = ((viewport.height - doc.snapshot.height * doc.view.zoom) / 2) * viewport.dpr
  doc.fitted = true
  doc.changed()
  viewport.invalidate()
}

function setZoom(doc: DocumentSession, zoom: number): void {
  doc.view.zoom = Math.min(64, Math.max(0.01, zoom))
}

export function zoomAt(factor: number, cssX = viewport.width / 2, cssY = viewport.height / 2, doc = store.doc): void {
  if (!doc) return
  const dpr = viewport.dpr
  const before = doc.view.zoom
  const docX = (cssX * dpr - doc.view.panX) / (before * dpr)
  const docY = (cssY * dpr - doc.view.panY) / (before * dpr)
  setZoom(doc, before * factor)
  doc.view.panX = cssX * dpr - docX * doc.view.zoom * dpr
  doc.view.panY = cssY * dpr - docY * doc.view.zoom * dpr
  doc.changed()
  viewport.invalidate()
}

export function actualPixels(): void {
  const doc = store.doc
  if (!doc) return
  zoomAt(1 / doc.view.zoom)
}

export function panBy(dx: number, dy: number): void {
  const doc = store.doc
  if (!doc) return
  doc.view.panX += dx * viewport.dpr
  doc.view.panY += dy * viewport.dpr
  doc.changed()
  viewport.invalidate()
}

export function displayFactory(): DisplayFactory {
  const engine = store.state.engine
  if (engine && !store.state.cpu) return (width, height) => new DocGpu(engine, width, height)
  return (width, height, composite) => new CpuDisplay(width, height, composite)
}

export function newDocument(name: string, width: number, height: number, background: 'white' | 'transparent'): Promise<void> {
  return guarded(async () => {
    store.set({ status: `Creating ${width} × ${height}…`, dialog: null })
    adopt(await DocumentSession.create(displayFactory(), name || `Untitled-${++untitled}`, width, height, background))
  }) as Promise<void>
}

// Image > Duplicate: a copy of the document with all its layers, as a new tab.
export function duplicateDocument(): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  return guarded(async () => {
    adopt(await DocumentSession.duplicate(displayFactory(), doc, `${doc.snapshot.name} copy`))
  }) as Promise<void>
}

export function nextUntitled(): string {
  return `Untitled-${untitled + 1}`
}

const IMAGE_TYPES = [
  { description: 'Images (PSD, PNG, JPEG)', accept: { 'image/vnd.adobe.photoshop': ['.psd', '.psb'], 'image/png': ['.png'], 'image/jpeg': ['.jpg', '.jpeg'] } },
]
const EXPORT_TYPES = {
  png: { description: 'PNG image', accept: { 'image/png': ['.png'] } },
  jpeg: { description: 'JPEG image', accept: { 'image/jpeg': ['.jpg'] } },
  psd: { description: 'Photoshop document', accept: { 'image/vnd.adobe.photoshop': ['.psd'] } },
}
const EXTENSIONS: Record<ExportFormat, string> = { png: 'png', jpeg: 'jpg', psd: 'psd' }

function showCompat(file: string, action: 'open' | 'save', report: CompatReport | null | undefined): void {
  if (report && (report.degraded.length > 0 || report.lost.length > 0)) store.set({ dialog: 'compat', compat: { file, action, report } })
}

async function pickImage(): Promise<File | null> {
  const picker = (window as unknown as { showOpenFilePicker?: (o: unknown) => Promise<FileSystemFileHandle[]> }).showOpenFilePicker
  if (!picker) throw new Error('showOpenFilePicker is not available')
  try {
    const [handle] = await picker({ types: IMAGE_TYPES, multiple: false })
    return handle ? await handle.getFile() : null
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
}

function baseName(name: string): string {
  return name.replace(/\.(png|jpe?g|psd|psb)$/i, '')
}

function mib(bytes: number): string {
  return `${(bytes / 2 ** 20).toFixed(bytes < 10 * 2 ** 20 ? 1 : 0)} MiB`
}

function progress(verb: string, name: string): (done: number, total: number) => void {
  return (done, total) => store.set({ status: `${verb} ${name}… ${Math.floor((done / Math.max(1, total)) * 100)}% of ${mib(total)}` })
}

export function openImage(): Promise<void> {
  return guarded(async () => {
    const file = await pickImage()
    if (!file) return
    store.set({ status: `Reading ${file.name}…` })
    const asset = await uploadFile(file, progress('Reading', file.name))
    try {
      store.set({ status: `Decoding ${file.name}…` })
      const { session, report } = await DocumentSession.openAsset(displayFactory(), baseName(file.name), asset)
      adopt(session)
      showCompat(file.name, 'open', report)
    } finally {
      releaseAsset(asset)
    }
  }) as Promise<void>
}

export function placeImage(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const file = await pickImage()
    if (!file) return
    const asset = await uploadFile(file, progress('Reading', file.name))
    try {
      const index = doc.layers.findIndex((l) => l.id === doc.activeLayerId) + 1
      await doc.commit('Place Embedded', [op('image.place', '', { name: baseName(file.name), x: 0, y: 0, index, asset_id: asset.asset_id })])
      store.set({ status: '' })
    } finally {
      releaseAsset(asset)
    }
  }) as Promise<void>
}

export function exportImage(format: ExportFormat): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${doc.snapshot.name}.${EXTENSIONS[format]}`, types: [EXPORT_TYPES[format]] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    store.set({ status: `Encoding ${handle.name}…` })
    const asset = await doc.exportAsset(format)
    try {
      const writable = await handle.createWritable()
      try {
        await downloadAsset(asset, (bytes) => writable.write(bytes as Uint8Array<ArrayBuffer>), progress('Writing', handle.name))
      } catch (error) {
        await writable.abort().catch(() => undefined)
        throw error
      }
      await writable.close()
      store.set({ status: `${format === 'psd' ? 'Saved' : 'Exported'} ${handle.name} (${mib(asset.size)})` })
      showCompat(handle.name, 'save', asset.export_report)
    } finally {
      releaseAsset(asset)
    }
  }) as Promise<void>
}

export function closeDocument(id = store.state.activeDoc): void {
  const doc = store.state.docs.find((d) => d.id === id)
  if (!doc) return
  doc.close()
  store.set((s) => {
    const docs = s.docs.filter((d) => d.id !== id)
    return { docs, activeDoc: s.activeDoc === id ? (docs[docs.length - 1]?.id ?? null) : s.activeDoc }
  })
}

export function undo(): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.undo())
}

export function redo(): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.redo())
}

function layerIndex(doc: DocumentSession, id: string): number {
  return doc.layers.findIndex((l) => l.id === id)
}

export function newLayer(): void {
  const doc = store.doc
  if (!doc) return
  const count = doc.layers.filter((n) => !isGroup(n)).length
  recordStep('New Layer', { kind: 'layer', command: 'new' })
  void guarded(() => doc.commit('New Layer', [op('layer.create', '', { name: `Layer ${count}`, index: layerIndex(doc, doc.activeLayerId) + 1 })]))
}

// Edit > Copy / Copy Merged / Cut / Paste (protocol §5.18): an in-app clipboard holding
// straight RGBA, shared by all open documents. Copy takes the selection's bounds
// (alpha times coverage), or the whole layer / canvas without a selection.
let clipboard: { readonly rect: Rect; readonly rgba: Uint8Array } | null = null

async function selectedPixels(doc: DocumentSession, merged: boolean): Promise<{ rect: Rect; rgba: Uint8Array } | null> {
  const mask = doc.mask
  const layer = doc.activeLayer
  const canvas = { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }
  const rect = intersect(mask ? mask.rect : merged || !layer ? canvas : layer.bounds, canvas)
  if (rect.w <= 0 || rect.h <= 0) return null
  const rgba = merged || !layer ? await doc.readComposite(rect, 0) : await doc.readLayer(layer.id, rect)
  let any = false
  for (let i = 0; i < rect.w * rect.h; i++) {
    if (mask) rgba[i * 4 + 3] = Math.round((rgba[i * 4 + 3]! * mask.bytes[i]!) / 255)
    any ||= rgba[i * 4 + 3]! > 0
  }
  return any ? { rect, rgba } : null
}

export async function copySelection(merged = false): Promise<boolean> {
  const doc = store.doc
  if (!doc) return false
  const layer = doc.activeLayer
  if (!merged && (!layer || !ownsPixels(layer) || isGroup(layer))) {
    store.set({ status: 'Could not complete the Copy command because the target layer has no pixels.' })
    return false
  }
  const got = await selectedPixels(doc, merged)
  if (!got) {
    store.set({ status: 'Could not complete the Copy command because the selected area is empty.' })
    return false
  }
  clipboard = got
  store.set({ status: `Copied ${got.rect.w} × ${got.rect.h} px${merged ? ' (merged)' : ''}.` })
  return true
}

export async function cutSelection(): Promise<void> {
  const doc = store.doc
  if (!doc || !doc.selection) return
  if (lockBlocks(doc, ['pixels', 'transparent'], 'complete the Cut command')) return
  if (!(await copySelection())) return
  const fill = backgroundFill(doc, doc.activeLayerId)
  const ops = fill ? [op('fill.apply', doc.activeLayerId, { color: fill })] : [op('pixels.clear', doc.activeLayerId, {})]
  void guarded(() => doc.commit('Cut', ops))
}

// Paste puts the clipboard on a new layer above the active one, where it was copied.
export function paste(): void {
  const doc = store.doc
  if (!doc) return
  if (!clipboard) {
    store.set({ status: 'Nothing to paste: copy pixels first (⌘C).' })
    return
  }
  const count = doc.layers.filter((n) => !isGroup(n)).length
  const { rect, rgba } = clipboard
  void guarded(() =>
    doc.commit('Paste', [op('pixels.paste', '', { rect, name: `Layer ${count}`, index: layerIndex(doc, doc.activeLayerId) + 1 })], { bin: rgba }),
  )
}

// Layer > New > Layer via Copy (⌘J) / Layer via Cut (⇧⌘J); without a selection ⌘J
// duplicates the layer, as in Photoshop.
export function layerViaCopy(cut: boolean): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (!doc.selection) {
    if (!cut) duplicateLayer()
    return
  }
  if (!ownsPixels(layer) || isGroup(layer)) {
    store.set({ status: `Could not complete the Layer via ${cut ? 'Cut' : 'Copy'} command because the target layer has no pixels.` })
    return
  }
  if (cut && lockBlocks(doc, ['pixels', 'transparent', 'position'], 'complete the Layer via Cut command')) return
  const count = doc.layers.filter((n) => !isGroup(n)).length
  const fill = cut ? backgroundFill(doc, layer.id) : null
  void guarded(() =>
    doc.commit(cut ? 'Layer via Cut' : 'Layer via Copy', [op('layer.via_copy', layer.id, { name: `Layer ${count}`, ...(cut ? { cut: true } : {}), ...(fill ? { fill } : {}) })]),
  )
}

export function duplicateLayer(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  recordStep('Duplicate Layer', { kind: 'layer', command: 'duplicate' })
  void guarded(() => doc.commit('Duplicate Layer', [op('layer.duplicate', layer.id, { name: `${layer.name} copy` })]))
}

export function deleteLayer(id?: string): void {
  const doc = store.doc
  if (!doc || doc.layers.length <= 1) return
  const ids = id ? [id] : doc.selectedTop
  if (ids.length === 0) return
  recordStep(ids.length > 1 ? 'Delete Layers' : 'Delete Layer', { kind: 'layer', command: 'delete' })
  void guarded(() => doc.commit(ids.length > 1 ? 'Delete Layers' : 'Delete Layer', ids.map((l) => op('layer.delete', l, {}))))
}

// Cmd-E: Merge Layers when several are selected, otherwise Merge Down.
export function mergeDown(): void {
  const doc = store.doc
  if (!doc) return
  const top = doc.selectedTop
  if (top.length > 1) {
    recordStep('Merge Layers', { kind: 'layer', command: 'mergeDown' })
    void guarded(() => doc.commit('Merge Layers', [op('layer.merge', top[0]!, { with: top.slice(1) })]))
    return
  }
  // Merge Group: the group's contents become one layer with the group's opacity and mode.
  if (doc.activeLayer?.kind === 'group') {
    recordStep('Merge Group', { kind: 'layer', command: 'mergeDown' })
    void guarded(() => doc.commit('Merge Group', [op('layer.merge', doc.activeLayerId, {})]))
    return
  }
  if (layerIndex(doc, doc.activeLayerId) <= 0) return
  recordStep('Merge Down', { kind: 'layer', command: 'mergeDown' })
  void guarded(() => doc.commit('Merge Down', [op('layer.merge_down', doc.activeLayerId, {})]))
}

// The top-level nodes, top of the stack first (a group stands for its contents).
function topLevel(doc: DocumentSession): LayerNode[] {
  return doc.layers.filter((n) => !n.parent_id).reverse()
}

// Shift-Cmd-E: every visible layer into the topmost visible one; hidden layers stay.
export function mergeVisible(): void {
  const doc = store.doc
  if (!doc) return
  const visible = topLevel(doc).filter((n) => n.visible)
  if (visible.length < 2) return
  recordStep('Merge Visible', { kind: 'layer', command: 'mergeVisible' })
  void guarded(() => doc.commit('Merge Visible', [op('layer.merge', visible[0]!.id, { with: visible.slice(1).map((n) => n.id) })]))
}

// Layer > Flatten Image: one opaque Background over white; hidden layers are discarded.
export function flattenImage(): void {
  const doc = store.doc
  if (!doc) return
  const all = topLevel(doc)
  if (all.length === 0) return
  recordStep('Flatten Image', { kind: 'layer', command: 'flatten' })
  void guarded(() =>
    doc.commit('Flatten Image', [op('layer.merge', all[0]!.id, { with: all.slice(1).map((n) => n.id), background: [255, 255, 255], name: 'Background' })]),
  )
}

export function setVisibility(id: string, visible: boolean): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit(visible ? 'Show Layer' : 'Hide Layer', [op('layer.visibility.set', id, { visible })]))
}

export function setOpacity(id: string, opacity: number): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Layer Opacity', [op('layer.opacity.set', id, { opacity: Math.round(opacity * 100) / 100 })]))
}

export function setBlend(id: string, mode: BlendMode | 'pass-through'): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Blending Change', [op('layer.blend.set', id, { mode })]))
}

export function renameLayer(id: string, name: string): void {
  const doc = store.doc
  if (doc && name.trim()) void guarded(() => doc.commit('Rename Layer', [op('layer.rename', id, { name: name.trim() })]))
}

export function reorderLayer(id: string, index: number): void {
  const doc = store.doc
  if (!doc) return
  const clamped = Math.max(0, Math.min(doc.layers.length - 1, index))
  if (clamped === layerIndex(doc, id)) return
  void guarded(() => doc.commit('Layer Order', [op('layer.reorder', id, { index: clamped })]))
}

// Layer > Arrange: among the layer's siblings (bottom to top), never below the
// Background, which itself stays put (Photoshop's rules).
export function arrangeLayer(where: 'front' | 'forward' | 'backward' | 'back'): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const isBackground = (n: LayerNode) => n.parent_id === null && n.name === 'Background' && doc.layers[0]?.id === n.id
  if (isBackground(layer)) {
    store.set({ status: 'Could not arrange the Background layer.' })
    return
  }
  const siblings = doc.layers.filter((n) => n.parent_id === layer.parent_id)
  const i = siblings.findIndex((n) => n.id === layer.id)
  const floor = siblings[0] && isBackground(siblings[0]) ? 1 : 0
  const top = siblings.length - 1
  const index = where === 'front' ? top : where === 'back' ? floor : where === 'forward' ? Math.min(i + 1, top) : Math.max(i - 1, floor)
  if (index === i) return
  const labels = { front: 'Bring to Front', forward: 'Bring Forward', backward: 'Send Backward', back: 'Send to Back' }
  void guarded(() => doc.commit(labels[where], [op('layer.move', layer.id, { parent: layer.parent_id, index })]))
}

// Layer > Align / Distribute: to the selection's bounds when there is one, else
// across the selected layers' bounds (to the canvas for a single layer).
export function alignLayers(edge: 'top' | 'vcenter' | 'bottom' | 'left' | 'hcenter' | 'right'): void {
  const doc = store.doc
  if (!doc) return
  const layers = doc.selectedTop.map((id) => doc.layers.find((n) => n.id === id)).filter((n): n is LayerNode => !!n && n.bounds.w > 0 && n.bounds.h > 0)
  if (layers.length === 0) return
  if (lockBlocks(doc, ['position'], 'align the layers')) return
  const union = (rs: readonly Rect[]): Rect => {
    const x = Math.min(...rs.map((r) => r.x))
    const y = Math.min(...rs.map((r) => r.y))
    return { x, y, w: Math.max(...rs.map((r) => r.x + r.w)) - x, h: Math.max(...rs.map((r) => r.y + r.h)) - y }
  }
  const t = doc.selection ?? (layers.length > 1 ? union(layers.map((n) => n.bounds)) : { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height })
  const ops = layers.flatMap((n) => {
    const b = n.bounds
    let dx = 0
    let dy = 0
    if (edge === 'left') dx = t.x - b.x
    if (edge === 'right') dx = t.x + t.w - (b.x + b.w)
    if (edge === 'hcenter') dx = Math.round(t.x + t.w / 2 - (b.x + b.w / 2))
    if (edge === 'top') dy = t.y - b.y
    if (edge === 'bottom') dy = t.y + t.h - (b.y + b.h)
    if (edge === 'vcenter') dy = Math.round(t.y + t.h / 2 - (b.y + b.h / 2))
    return dx !== 0 || dy !== 0 ? [op('layer.translate', n.id, { dx, dy })] : []
  })
  if (ops.length === 0) return
  void guarded(() => doc.commit('Align', ops))
}

// Distribute: three or more layers, their centres (or edges) evenly spaced between the outermost two.
export function distributeLayers(edge: 'top' | 'vcenter' | 'bottom' | 'left' | 'hcenter' | 'right'): void {
  const doc = store.doc
  if (!doc) return
  const layers = doc.selectedTop.map((id) => doc.layers.find((n) => n.id === id)).filter((n): n is LayerNode => !!n && n.bounds.w > 0 && n.bounds.h > 0)
  if (layers.length < 3) {
    store.set({ status: 'Select three or more layers to distribute them.' })
    return
  }
  if (lockBlocks(doc, ['position'], 'distribute the layers')) return
  const key = (b: Rect): number =>
    edge === 'left' ? b.x : edge === 'right' ? b.x + b.w : edge === 'hcenter' ? b.x + b.w / 2 : edge === 'top' ? b.y : edge === 'bottom' ? b.y + b.h : b.y + b.h / 2
  const sorted = [...layers].sort((a, b) => key(a.bounds) - key(b.bounds))
  const first = key(sorted[0]!.bounds)
  const step = (key(sorted[sorted.length - 1]!.bounds) - first) / (sorted.length - 1)
  const horizontal = edge === 'left' || edge === 'right' || edge === 'hcenter'
  const ops = sorted.flatMap((n, i) => {
    const d = Math.round(first + step * i - key(n.bounds))
    return d !== 0 ? [op('layer.translate', n.id, horizontal ? { dx: d, dy: 0 } : { dx: 0, dy: d })] : []
  })
  if (ops.length > 0) void guarded(() => doc.commit('Distribute', ops))
}

export function moveLayer(id: string, parent: string | null, index: number): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Layer Order', [op('layer.move', id, { parent, index })]))
}

// Layer > Group Layers (⌘G): wraps the active layer, or with `empty` adds a new
// group above it (the Layers panel folder button).
export function groupLayer(empty = false): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const top = doc.selectedTop
  if (!empty && top.length > 1) {
    void guarded(() => doc.commit('Group Layers', [op('layer.group', top[0]!, { with: top.slice(1) })]))
    return
  }
  void guarded(() => doc.commit(empty ? 'New Group' : 'Group Layers', [op('layer.group', layer.id, empty ? { empty: true } : {})]))
}

// Layer > New Adjustment Layer: a new layer above the active one with Photoshop's
// defaults and a reveal-all mask; the Properties panel then shows its settings.
export function newAdjustmentLayer(kind: Adjustment['kind']): void {
  const doc = store.doc
  if (!doc) return
  const count = doc.layers.filter((n) => n.adjustment?.kind === kind).length + 1
  const name = `${ADJUST_LABELS[kind]} ${count}`
  const index = layerIndex(doc, doc.activeLayerId) + 1
  store.set((s) => ({ panels: { ...s.panels, properties: true }, tabs: { ...s.tabs, properties: 0 } }))
  recordStep(`New ${ADJUST_LABELS[kind]} Layer`, { kind: 'adjustmentLayer', adjKind: kind })
  void guarded(() => doc.commit(`New ${ADJUST_LABELS[kind]} Layer`, [op('adjustment.create', '', { ...adjustArgs(defaultAdjustment(kind)), name, index })]))
}

// The Properties panel edits an adjustment layer live (previewAdjustment) and
// records a history step when a gesture ends.
export function commitAdjustment(id: string, adj: Adjustment): void {
  const doc = store.doc
  if (!doc) return
  doc.previewAdjustment(id, adj)
  void guarded(() => doc.commit(`Modify ${ADJUST_LABELS[adj.kind]} Layer`, [op('adjustment.update', id, adjustArgs(adj))])).finally(() => doc.previewAdjustment(id, null))
}

// Layer > Layer Style: opens the dialog on `page`; only layers with pixels have styles.
export function openLayerStyle(page: StylePage = 'blending'): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (!ownsPixels(layer)) {
    store.set({ status: `Could not open Layer Style because the target layer is ${isGroup(layer) ? 'a group' : 'an adjustment layer'}.` })
    return
  }
  store.set({ dialog: 'layerStyle', stylePage: page })
}

// The Layer Style dialog previews through commits: the first one is a new history
// step, the rest amend it, so the dialog leaves one "Layer Style" step (or none
// after Cancel, which undoes it).
export function previewLayerStyle(id: string, style: LayerStyleSpec, fill: number, opacity: number, first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const ops = [op('layer.style.set', id, { style: hasEffects(style) ? style : null }), op('layer.fill.set', id, { fill: Math.round(fill * 100) / 100 }), op('layer.opacity.set', id, { opacity: Math.round(opacity * 100) / 100 })]
  return guarded(() => doc.commit('Layer Style', ops, { amend: !first })).then(() => undefined)
}

export function setFill(id: string, fill: number): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Fill Opacity', [op('layer.fill.set', id, { fill: Math.round(fill * 100) / 100 })]))
}

// A Layers panel lock button: toggles one of the four locks (protocol §5.14).
export function toggleLock(id: string, name: LockName): void {
  const doc = store.doc
  const node = doc?.layers.find((n) => n.id === id)
  if (!doc || !node) return
  const locks = { ...NO_LOCKS, ...node.locks, [name]: !(node.locks?.[name] ?? false) }
  void guarded(() => doc.commit(locks[name] ? 'Lock Layer' : 'Unlock Layer', [op('layer.locks.set', id, locks)]))
}

export function ungroupLayer(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (!isGroup(layer)) {
    store.set({ status: 'Ungroup Layers needs a layer group as the target.' })
    return
  }
  void guarded(() => doc.commit('Ungroup Layers', [op('layer.ungroup', layer.id, {})]))
}

export function translateLayer(ids: string | readonly string[], dx: number, dy: number, onReceipt: () => void): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const list = typeof ids === 'string' ? [ids] : ids
  return guarded(() => doc.commit('Move', list.map((id) => op('layer.translate', id, { dx, dy })), { onApply: onReceipt })).then(() => undefined)
}

// Edit > Fill… (Shift+F5): Photoshop's Contents choices at an opacity, through fill.apply.
export function fillWith(contents: 'fg' | 'bg' | 'black' | 'gray' | 'white' | 'pattern', opacity: number, patternId?: string): void {
  const doc = store.doc
  if (!doc) return
  if (lockBlocks(doc, ['pixels'], 'complete the Fill command')) return
  if (contents === 'pattern') {
    const p = store.state.patterns.find((q) => q.id === patternId) ?? store.state.patterns[0]
    if (!p) return
    if (doc.maskTarget || doc.channelTarget) {
      store.set({ status: 'Pattern fills work on layer pixels only.' })
      return
    }
    recordStep('Fill', { kind: 'fill', contents, opacity, patternId: p.id })
    void guarded(() => doc.commit('Fill', [op('fill.pattern', doc.activeLayerId, { w: p.w, h: p.h, opacity, binary_index: 0 })], { bin: p.rgba }))
    return
  }
  const colors = { fg: store.state.fg, bg: store.state.bg, black: [0, 0, 0], gray: [128, 128, 128], white: [255, 255, 255] } as const
  const c = colors[contents]
  const alpha = Math.round(Math.min(1, Math.max(0, opacity)) * 255)
  if (alpha === 0) return
  recordStep('Fill', { kind: 'fill', contents, opacity })
  void guarded(() => doc.commit('Fill', [op('fill.apply', doc.activeLayerId, { color: [c[0], c[1], c[2], alpha], ...channelArg(doc) })]))
}

// Edit > Define Pattern: the composite inside a rectangular selection (or the whole
// canvas) becomes a pattern preset, as Photoshop does.
export async function definePattern(): Promise<void> {
  const doc = store.doc
  if (!doc) return
  const sel = doc.selection
  const rect = sel ? intersect(sel, { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }) : { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }
  if (rect.w <= 0 || rect.h <= 0 || rect.w > 4096 || rect.h > 4096) {
    store.set({ status: 'Could not define the pattern: use a rectangular selection up to 4096 pixels on a side.' })
    return
  }
  const rgba = await doc.readComposite(rect, 0)
  const n = store.state.patterns.length + 1
  const pattern = { id: `pattern-${Date.now()}`, name: `Pattern ${n}`, w: rect.w, h: rect.h, rgba }
  store.set((s) => ({ patterns: [...s.patterns, pattern], status: `Defined "${pattern.name}" (${rect.w} × ${rect.h} px).` }))
}

// Image > Trim…: the canvas cropped to what differs from transparency or from a corner
// pixel's colour, on the chosen sides (read from the composite).
export async function trimImage(basis: 'transparent' | 'topLeft' | 'bottomRight', sides: { top: boolean; bottom: boolean; left: boolean; right: boolean }): Promise<void> {
  const doc = store.doc
  if (!doc) return
  const w = doc.snapshot.width
  const h = doc.snapshot.height
  const px = await doc.readComposite({ x: 0, y: 0, w, h }, 0)
  const ref = basis === 'topLeft' ? 0 : (w * h - 1) * 4
  const differs = (i: number): boolean =>
    basis === 'transparent' ? px[i + 3]! > 0 : px[i] !== px[ref] || px[i + 1] !== px[ref + 1] || px[i + 2] !== px[ref + 2] || px[i + 3] !== px[ref + 3]
  let x0 = w
  let y0 = h
  let x1 = -1
  let y1 = -1
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      if (!differs((y * w + x) * 4)) continue
      if (x < x0) x0 = x
      if (x > x1) x1 = x
      if (y < y0) y0 = y
      y1 = y
    }
  }
  if (x1 < 0) {
    store.set({ status: 'Could not trim because the whole image would be removed.' })
    return
  }
  const left = sides.left ? x0 : 0
  const top = sides.top ? y0 : 0
  const right = sides.right ? x1 + 1 : w
  const bottom = sides.bottom ? y1 + 1 : h
  if (left === 0 && top === 0 && right === w && bottom === h) {
    store.set({ status: 'Nothing to trim.' })
    return
  }
  recordStep('Trim', { kind: 'trim', basis, sides })
  void guarded(() => doc.commit('Trim', [op('canvas.crop', '', { x: left, y: top, w: right - left, h: bottom - top })])).then(() => fit())
}

export function fillSelection(which: 'fg' | 'bg' = 'fg'): void {
  const doc = store.doc
  if (!doc) return
  const color = which === 'fg' ? store.state.fg : store.state.bg
  if (lockBlocks(doc, ['pixels'], 'complete the Fill command')) return
  void guarded(() => doc.commit('Fill', [op('fill.apply', doc.activeLayerId, { color: [...color, 255], ...channelArg(doc) })]))
}

function channelArg(doc: DocumentSession): { channel?: 'mask' | 'alpha'; channel_id?: string } {
  if (doc.channelTarget) return { channel: 'alpha', channel_id: doc.channelTarget }
  return doc.maskTarget ? { channel: 'mask' } : {}
}

export type MaskSource = 'reveal_all' | 'hide_all' | 'selection' | 'selection_inverse'

export function addMask(from?: MaskSource): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, { locks: { verb: 'add a layer mask', refuse: [] } })
  if (!layer) return
  if (layer.mask) {
    store.set({ status: 'The layer already has a layer mask.' })
    return
  }
  const source = from ?? (doc.selection ? 'selection' : 'reveal_all')
  void guarded(() => doc.commit('Add Layer Mask', [op('mask.add', layer.id, { from: source })])).then(() => {
    doc.setActive(layer.id, true)
    viewport.invalidate()
  })
}

export function deleteMask(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !id || !doc.layers.find((n) => n.id === id)?.mask) return
  void guarded(() => doc.commit('Delete Layer Mask', [op('mask.delete', id, {})])).then(() => viewport.invalidate())
}

export function applyMask(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !id || !doc.layers.find((n) => n.id === id)?.mask) return
  void guarded(() => doc.commit('Apply Layer Mask', [op('mask.apply', id, {})])).then(() => viewport.invalidate())
}

export function enableMask(id: string, enabled: boolean): void {
  const doc = store.doc
  if (!doc || !doc.layers.find((n) => n.id === id)?.mask) return
  void guarded(() => doc.commit(enabled ? 'Enable Layer Mask' : 'Disable Layer Mask', [op('mask.enable', id, { enabled })])).then(() =>
    viewport.invalidate(),
  )
}

export function moveSelectedPixels(id: string, dx: number, dy: number): Promise<void> {
  const doc = store.doc
  if (!doc || (dx === 0 && dy === 0)) return Promise.resolve()
  const fill = backgroundFill(doc, id)
  return guarded(() => doc.commit('Move', [op('pixels.move', id, fill ? { dx, dy, fill } : { dx, dy })])).then(() => undefined)
}

export function backgroundFill(doc: DocumentSession, id: string): [number, number, number, number] | null {
  return doc.layers[0]?.id === id && doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : null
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

function selectionOp<K extends OpName>(label: string, name: K, args: OpArgs[K], target = ''): Promise<void> {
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
  store.set({ draft: { ...draft, cursor: null } })
  void selectShape('Polygonal Lasso', { kind: 'polygon', points: draft.points }, draft.mode).finally(() => store.set({ draft: null }))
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

// Select > Modify > Border / Smooth / Expand / Contract.
export function modifySelection(kind: ModifyKind, radius: number): void {
  if (!store.doc?.selection) return
  const label = { border: 'Border', smooth: 'Smooth', expand: 'Expand', contract: 'Contract' }[kind]
  void selectionOp(label, 'selection.modify', { kind, radius }).then(() => {
    if (store.doc && !store.doc.selection) store.set({ status: 'No pixels are selected.' })
  })
}

// Edit > Stroke.
export function strokeSelection(width: number, color: Rgb, location: 'inside' | 'center' | 'outside', opacity: number): void {
  const doc = store.doc
  if (!doc?.selection) return
  const layer = guardLayer(doc, { group: 'complete the Stroke command', text: 'stroking it', locks: { verb: 'complete the Stroke command', refuse: ['pixels'] }, mask: 'Stroke does not work on a layer mask yet.' })
  if (!layer) return
  void guarded(() => doc.commit('Stroke', [op('stroke.selection', layer.id, { width, color: [...color], location, opacity })]))
}

export type ColorRangeKind = 'sampled' | 'highlights' | 'midtones' | 'shadows'

// The Color Range coverage of one pixel (protocol §5.6.2), for the dialog's preview.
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

// A click on the image while Color Range is open samples the composite (Shift adds).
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
    if (store.doc && !store.doc.selection) store.set({ status: 'No pixels are selected.' })
  })
}

export function reselect(): void {
  if (store.doc?.canReselect) selectionOp('Reselect', 'selection.reselect', {})
}

// Q / the toolbar button / Select > Edit in Quick Mask Mode.
export function toggleQuickMask(): void {
  const doc = store.doc
  if (!doc) return
  if (!doc.quickMask) {
    void selectionOp('Quick Mask', 'quickmask.enter', {})
    return
  }
  void selectionOp('Clear Quick Mask', 'quickmask.exit', {}).then(() => {
    if (store.doc === doc && !doc.quickMask && !doc.selection) store.set({ status: 'No pixels are selected.' })
  })
}

// Select > Save Selection: a new channel, or combined into an existing one.
export function saveSelection(target: { name: string } | { channel: string; mode: SelectionMode }): void {
  const doc = store.doc
  if (!doc || !doc.selection) return
  const args = 'name' in target ? (target.name ? { name: target.name } : {}) : { channel_id: target.channel, mode: target.mode }
  void selectionOp('Save Selection', 'channel.save', args)
}

// Select > Load Selection and Cmd-click on a channel thumbnail.
export function loadSelection(channel: string, mode: SelectionMode = 'replace', invert = false): void {
  void selectionOp('Load Selection', 'selection.load', { channel_id: channel, mode, ...(invert ? { invert } : {}) })
}

export function renameChannel(channel: string, name: string): void {
  const doc = store.doc
  const old = doc?.channels.find((c) => c.id === channel)
  if (!doc || !old || !name || old.name === name) return
  void selectionOp('Channel Properties', 'channel.rename', { channel_id: channel, name })
}

export function deleteChannel(channel: string): void {
  void selectionOp('Delete Channel', 'channel.delete', { channel_id: channel })
}

// The Pen tool places an anchor in the active path's open subpath, starting a Work
// Path (or a new subpath) when there is none; `close` joins it to its first anchor.
export function penAnchor(x: number, y: number, handle: { x: number; y: number } | null, close: boolean): void {
  const doc = store.doc
  if (!doc) return
  const path = pathOf(doc.snapshot.paths, store.state.activePath)
  const anchor = roundAnchor(handle ? smooth(x, y, handle.x, handle.y) : corner(x, y))
  const index = store.state.penSubpath
  const subpaths = [...(path?.subpaths ?? [])]
  let label = 'Add Anchor Point'
  let next: number | null = index
  if (path && index !== null && subpaths[index] && !subpaths[index]!.closed) {
    const sp = subpaths[index]!
    if (close) {
      const anchors = [...sp.anchors]
      if (handle) anchors[0] = roundAnchor(smooth(anchors[0]![0], anchors[0]![1], handle.x, handle.y))
      subpaths[index] = { closed: true, anchors }
      label = 'Close Path'
      next = null
    } else subpaths[index] = { closed: false, anchors: [...sp.anchors, anchor] }
  } else {
    subpaths.push({ closed: false, anchors: [anchor] })
    next = subpaths.length - 1
    if (!path) label = 'Work Path'
  }
  const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
  const args = path ? { path_id: path.id, subpaths } : { subpaths }
  void guarded(() => doc.commit(label, [op('path.set', '', args)])).then(() => {
    const made = path ? path.id : (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))?.id
    store.set({ activePath: made ?? null, penSubpath: next })
    viewport.invalidate()
  })
}

// Path Selection / Direct Selection: commit an edited geometry.
export function editPath(id: string, subpaths: readonly Subpath[], label: string): void {
  const doc = store.doc
  if (!doc) return
  void guarded(() => doc.commit(label, [op('path.set', '', { path_id: id, subpaths })])).then(() => viewport.invalidate())
}

// Delete with the Direct Selection tool: remove the selected anchor.
export function deletePathAnchor(): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, store.state.activePath) : null
  const ref = store.state.pathAnchor
  if (!doc || !path || !ref || !path.subpaths[ref.subpath]?.anchors[ref.index]) return
  const subpaths = deleteAnchor(path.subpaths, ref)
  store.set({ pathAnchor: null, penSubpath: null })
  if (subpaths.length === 0) return deletePath(path.id)
  editPath(path.id, subpaths, 'Delete Anchor Point')
}

// Enter / Escape with the Pen tool: leave the open subpath as it is.
export function penFinish(): void {
  store.set({ penSubpath: null })
}

export function selectPath(id: string | null): void {
  store.set({ activePath: id, penSubpath: null, pathAnchor: null })
}

// Cmd-Enter and the Paths panel's "Load path as a selection" (Shift adds, Option subtracts).
export function selectionFromPath(id = store.state.activePath, mode: SelectionMode = 'replace'): void {
  const doc = store.doc
  if (!doc || !id) return
  void selectionOp('Make Selection', 'selection.from_path', { path_id: id, mode })
}

export function fillPath(id = store.state.activePath): void {
  const doc = store.doc
  const layer = doc && guardLayer(doc, { group: 'fill the path', text: 'filling it', locks: { verb: 'fill the path', refuse: ['pixels'] }, mask: 'Fill Path does not work on a layer mask yet.' })
  if (!doc || !layer || !id) return
  void guarded(() => doc.commit('Fill Path', [op('path.fill', layer.id, { path_id: id, color: [...store.state.fg, 255] })]))
}

// Stroke Path with the brush: dabs along the flattened path at the brush's spacing.
export function strokePath(id = store.state.activePath): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, id) : null
  const layer = doc && guardLayer(doc, { group: 'stroke the path', text: 'painting on it', locks: { verb: 'stroke the path', refuse: ['pixels'] } })
  if (!doc || !path || !layer) return
  const { size, hardness, opacity, flow } = store.state.brush
  const dabs: number[] = []
  for (const line of flatten(path.subpaths)) {
    const run = new DabPath(size)
    for (let i = 0; i + 1 < line.length; i += 2) run.add(line[i]!, line[i + 1]!)
    dabs.push(...run.all)
  }
  if (dabs.length === 0) return
  const args = { tool: 'brush' as const, color: [...store.state.fg] as Rgb, size, hardness, opacity, flow, clip: null, dabs, ...channelArg(doc) }
  void guarded(() => doc.commit('Stroke Path', [op('stroke.apply', layer.id, args)]))
}

// Paths panel "Make work path from selection" (tolerance 2 px, Photoshop's default).
export function pathFromSelection(tolerance = 2): void {
  const doc = store.doc
  if (!doc?.selection) return
  const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
  void guarded(() => doc.commit('Make Work Path', [op('path.from_selection', '', { tolerance })])).then(() => {
    const made = (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))
    if (made) store.set({ activePath: made.id, penSubpath: null })
    viewport.invalidate()
  })
}

export function deletePath(id = store.state.activePath): void {
  const doc = store.doc
  if (!doc || !id) return
  void selectionOp('Delete Path', 'path.delete', { path_id: id }).then(() => {
    if (store.state.activePath === id) store.set({ activePath: null, penSubpath: null })
  })
}

export function renamePath(id: string, name: string): void {
  const doc = store.doc
  const path = doc ? pathOf(doc.snapshot.paths, id) : null
  if (!doc || !path || !name || path.name === name) return
  void selectionOp('Rename Path', 'path.rename', { path_id: id, name })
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

export function setTool(tool: ToolId): void {
  const doc = store.doc
  if (store.state.textEdit && tool !== 'type') commitText()
  store.set({ tool, menu: null, draft: null, crop: tool === 'crop' && doc ? { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height } : null })
  viewport.invalidate()
}

export function beginText(x: number, y: number): void {
  const doc = store.doc
  if (!doc) return
  const t = store.state.typeSettings
  const spec: TextSpec = { content: '', font: fontString(t.family, t.style), size: t.size, color: store.state.fg, x: Math.round(x), y: Math.round(y), align: t.align, leading: Math.round(t.size * 1.2), antialias: true }
  store.set({ textEdit: { layerId: null, spec } })
  viewport.invalidate()
}

export function editTextLayer(id: string): void {
  const doc = store.doc
  const node = doc?.layers.find((n) => n.id === id)
  if (!doc || !node || node.kind !== 'text' || !node.text) return
  doc.setActive(id)
  doc.display.setHidden(id)
  store.set({ textEdit: { layerId: id, spec: node.text } })
  viewport.invalidate()
}

export function updateText(patch: Partial<TextSpec>): void {
  const edit = store.state.textEdit
  if (!edit) return
  store.set({ textEdit: { ...edit, spec: { ...edit.spec, ...patch } } })
}

export function cancelText(): void {
  store.doc?.display.setHidden(null)
  store.set({ textEdit: null })
  viewport.invalidate()
}

export function commitText(): void {
  const doc = store.doc
  const edit = store.state.textEdit
  if (!doc || !edit) return
  if (edit.spec.content.trim() === '') return cancelText()
  const { rect, rgba } = render(edit.spec)
  const name = edit.spec.content.split('\n')[0]!.slice(0, 40)
  const textOp = edit.layerId
    ? op('text.update', edit.layerId, { text: edit.spec, rect, binary_index: 0 })
    : op('text.create', '', { name, text: edit.spec, rect, binary_index: 0 })
  const node = edit.layerId ? doc.layers.find((n) => n.id === edit.layerId) : undefined
  const autoNamed = node?.text && node.name === node.text.content.split('\n')[0]!.slice(0, 40)
  const ops = autoNamed && node.name !== name ? [textOp, op('layer.rename', edit.layerId!, { name })] : [textOp]
  store.set({ textEdit: null })
  const label = edit.layerId ? 'Edit Type Layer' : 'Type Layer'
  void guarded(() => doc.commit(label, ops, { bin: rgba, onApply: () => doc.display.setHidden(null) })).finally(() => {
    doc.display.setHidden(null)
    viewport.invalidate()
  })
}

export function rasterizeType(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  const kind = doc?.layers.find((n) => n.id === id)?.kind
  if (!doc || !id || (kind !== 'text' && kind !== 'shape' && kind !== 'fill')) return
  const label = kind === 'shape' ? 'Rasterize Shape' : kind === 'fill' ? 'Rasterize Fill Content' : 'Rasterize Type'
  void guarded(() => doc.commit(label, [op('layer.rasterize', id, {})]))
}

// Layer > New Fill Layer: a Solid Color fill in the foreground colour, or a Gradient
// fill from the foreground to the background colour (Photoshop's defaults); the
// Properties panel edits it. With a selection the worker masks it to the selection.
export function newFillLayer(kind: 'solid' | 'gradient'): void {
  const doc = store.doc
  if (!doc) return
  const fg = store.state.fg
  const bg = store.state.bg
  const fill: FillLayerWire =
    kind === 'solid'
      ? { kind: 'solid', color: [fg[0], fg[1], fg[2]] }
      : { kind: 'gradient', from: [fg[0], fg[1], fg[2]], to: [bg[0], bg[1], bg[2]], style: 'linear', angle: 90, scale: 100, reverse: false }
  const base = kind === 'solid' ? 'Color Fill' : 'Gradient Fill'
  const count = doc.layers.filter((n) => n.fill_layer?.kind === kind).length + 1
  const index = layerIndex(doc, doc.activeLayerId) + 1
  store.set((s) => ({ panels: { ...s.panels, properties: true }, tabs: { ...s.tabs, properties: 0 } }))
  void guarded(() => doc.commit(`New Fill Layer`, [op('fill_layer.create', '', { fill, name: `${base} ${count}`, index })]))
}

export function updateFillLayer(id: string, fill: FillLayerWire): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Edit Fill Layer', [op('fill_layer.update', id, { fill })]))
}

const SHAPE_LABELS: Record<ShapeKind, string> = { rect: 'Rectangle', rounded_rect: 'Rounded Rectangle', ellipse: 'Ellipse' }

// Rectangle / Rounded Rectangle / Ellipse tools: a new shape layer above the active
// layer, filled with the foreground color (Photoshop's default fill).
export function createShape(kind: ShapeKind, box: { x: number; y: number; w: number; h: number }): void {
  const doc = store.doc
  if (!doc) return
  const fg = store.state.fg
  const count = doc.layers.filter((n) => n.shape?.kind === kind).length + 1
  const shape: ShapeSpecWire = { kind, ...box, fill: [fg[0], fg[1], fg[2]], ...(kind === 'rounded_rect' ? { radius: store.state.shapeRadius } : {}) }
  const index = layerIndex(doc, doc.activeLayerId) + 1
  void guarded(() => doc.commit(`${SHAPE_LABELS[kind]} Tool`, [op('shape.create', '', { shape, name: `${SHAPE_LABELS[kind]} ${count}`, index })]))
}

export function updateShape(id: string, shape: ShapeSpecWire): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('Edit Shape', [op('shape.update', id, { shape })]))
}

export function setCrop(rect: { x: number; y: number; w: number; h: number } | null): void {
  store.set({ crop: rect })
  viewport.invalidate()
}

export function cancelCrop(): void {
  const doc = store.doc
  setCrop(doc ? { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height } : null)
}

export function commitCrop(): void {
  const doc = store.doc
  const crop = store.state.crop
  if (!doc || !crop) return
  const full = crop.x === 0 && crop.y === 0 && crop.w === doc.snapshot.width && crop.h === doc.snapshot.height
  if (full || crop.w < 1 || crop.h < 1) return
  store.set({ crop: null })
  void guarded(() => doc.commit('Crop', [op('canvas.crop', '', { ...crop })])).then(() => {
    if (store.state.tool === 'crop' && store.doc) setCrop({ x: 0, y: 0, w: store.doc.snapshot.width, h: store.doc.snapshot.height })
  })
}

export function swapColors(): void {
  store.set((s) => ({ fg: s.bg, bg: s.fg }))
}

export function resetColors(): void {
  store.set({ fg: [0, 0, 0], bg: [255, 255, 255] })
}

// Background Eraser (protocol §5): the stroke so far, re-sent while dragging; the
// first call is a new History step and the rest amend it.
export function backgroundErase(dabs: readonly number[], first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const { size, hardness } = store.state.eraser
  const { sampling, limits, tolerance, protect } = store.state.bgEraser
  const args: OpArgs['pixels.background_erase'] = { dabs, size, hardness, tolerance, sampling, limits, ...(protect ? { protect: [...store.state.fg] } : {}) }
  return guarded(() => doc.commit('Background Eraser', [op('pixels.background_erase', doc.activeLayerId, args)], { amend: !first })).then(() => viewport.invalidate())
}

// Magic Eraser (protocol §5.1): erases the region the Paint Bucket would fill. On the
// Background Photoshop first makes it a normal layer, "Layer 0".
export function magicErase(x: number, y: number): void {
  const doc = store.doc
  if (!doc) return
  const m = store.state.magicEraser
  if (x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return
  const layer = guardLayer(doc, { group: 'use the Magic Eraser', mask: 'The Magic Eraser works on layer pixels only.', text: 'erasing it', locks: { verb: 'use the magic eraser', refuse: ['pixels', 'transparent'] } })
  if (!layer) return
  const args: OpArgs['pixels.magic_erase'] = { x, y, tolerance: m.tolerance, contiguous: m.contiguous, antialias: m.antialias, opacity: m.opacity, sample: m.allLayers ? 'composite' : 'layer' }
  const background = layer.parent_id === null && layer.name === 'Background' && doc.layers[0]?.id === layer.id
  const ops = [...(background ? [op('layer.rename', layer.id, { name: 'Layer 0' })] : []), op('pixels.magic_erase', layer.id, args)]
  void guarded(() => doc.commit('Magic Eraser', ops))
}

export function floodFill(x: number, y: number): void {
  const doc = store.doc
  if (!doc) return
  const { fg, bucket } = store.state
  if (x < 0 || y < 0 || x >= doc.snapshot.width || y >= doc.snapshot.height) return
  if (!guardLayer(doc, { group: 'use the Paint Bucket', mask: 'The Paint Bucket does not work on a layer mask yet.', text: 'filling it', locks: { verb: 'use the paint bucket', refuse: ['pixels'] } })) return
  const args: OpArgs['fill.flood'] = {
    x,
    y,
    color: [...fg, Math.round(bucket.opacity * 255)],
    tolerance: bucket.tolerance,
    contiguous: bucket.contiguous,
    sample: bucket.allLayers ? 'composite' : 'layer',
  }
  void guarded(() => doc.commit('Paint Bucket', [op('fill.flood', doc.activeLayerId, args)]))
}

export function applyGradient(x0: number, y0: number, x1: number, y1: number): void {
  const doc = store.doc
  if (!doc || (x0 === x1 && y0 === y1)) return
  const { fg, bg, gradient } = store.state
  const [from, to] = gradientStops(gradient.preset, gradient.reverse, fg, bg)
  const args: OpArgs['gradient.apply'] = { kind: gradient.kind, x0, y0, x1, y1, from, to, opacity: gradient.opacity, ...channelArg(doc) }
  if (lockBlocks(doc, ['pixels'], 'use the gradient tool')) return
  void guarded(() => doc.commit('Gradient', [op('gradient.apply', doc.activeLayerId, args)]))
}


export function previewAdjust(adj: Adjustment | null): void {
  const doc = store.doc
  if (!doc) return
  doc.display.setAdjust(adj && !doc.maskTarget && !doc.channelTarget ? doc.activeLayerId : null, adj)
  viewport.invalidate()
}

export function applyAdjust(adj: Adjustment): void {
  const doc = store.doc
  if (!doc) return
  doc.display.setAdjust(null, null)
  const layer = guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', locks: { verb: 'complete the command', refuse: ['pixels'] } })
  if (!layer) {
    viewport.invalidate()
    return
  }
  recordStep(ADJUST_LABELS[adj.kind], { kind: 'adjust', adj })
  if (doc.maskTarget || doc.channelTarget) {
    void guarded(() => doc.commit(ADJUST_LABELS[adj.kind], [op('adjust.apply', layer.id, { ...adjustArgs(adj), ...channelArg(doc) })])).then(() =>
      viewport.invalidate(),
    )
    return
  }
  if (layer.bounds.w > 0 && layer.bounds.h > 0) doc.display.bakeAdjust(layer.id, layer.bounds, adj)
  viewport.invalidate()
  void commitLocal(doc, ADJUST_LABELS[adj.kind], [op('adjust.apply', layer.id, adjustArgs(adj))], layer.id).finally(() => viewport.invalidate())
}

// Image > Auto Tone / Auto Contrast / Auto Color and Adjustments > Equalize: computed by
// the worker from the layer's histogram (protocol §5.7), applied at once as in Photoshop.
export function autoAdjust(mode: 'tone' | 'contrast' | 'color' | 'equalize'): void {
  const doc = store.doc
  if (!doc) return
  const layer = guardLayer(doc, { group: 'complete the command', hidden: 'complete the command', mask: 'This command works on layer pixels only.', locks: { verb: 'complete the command', refuse: ['pixels'] } })
  if (!layer) return
  const labels = { tone: 'Auto Tone', contrast: 'Auto Contrast', color: 'Auto Color', equalize: 'Equalize' } as const
  recordStep(labels[mode], { kind: 'autoAdjust', mode })
  void guarded(() => doc.commit(labels[mode], [op('adjust.auto', layer.id, { mode })])).finally(() => viewport.invalidate())
}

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

export async function layerHistogram(): Promise<Uint32Array | null> {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer || isGroup(layer) || layer.bounds.w <= 0 || layer.bounds.h <= 0) return null
  const px = await doc.display.readPixels({ layer: layer.id }, layer.bounds)
  const bins = new Uint32Array(256)
  for (let i = 0; i < px.length; i += 4) {
    if (px[i + 3] === 0) continue
    bins[Math.round(0.299 * px[i]! + 0.587 * px[i + 1]! + 0.114 * px[i + 2]!)]!++
  }
  return bins
}

export function resizeImage(width: number, height: number, resample: 'bicubic' | 'bilinear' | 'nearest'): void {
  const doc = store.doc
  if (!doc) return
  recordStep('Image Size', { kind: 'imageSize', width, height, resample })
  void guarded(() => doc.commit('Image Size', [op('image.resize', '', { width, height, resample })]))
}

export function resizeCanvas(width: number, height: number, anchor: readonly [number, number]): void {
  const doc = store.doc
  if (!doc) return
  recordStep('Canvas Size', { kind: 'canvasSize', width, height, anchor: [anchor[0], anchor[1]] })
  const fill: Rgba | undefined = doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : undefined
  void guarded(() => doc.commit('Canvas Size', [op('canvas.resize', '', { width, height, anchor: [anchor[0], anchor[1]], ...(fill ? { fill } : {}) })]))
}

// Image > Image Rotation (protocol §5.19): the whole canvas, losslessly.
export function rotateImage(rotation: 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v'): void {
  const doc = store.doc
  if (!doc) return
  const labels = { cw90: 'Rotate 90° Clockwise', ccw90: 'Rotate 90° Counter Clockwise', '180': 'Rotate 180°', flip_h: 'Flip Canvas Horizontal', flip_v: 'Flip Canvas Vertical' }
  recordStep(labels[rotation], { kind: 'rotate', rotation })
  void guarded(() => doc.commit(labels[rotation], [op('image.rotate', '', { rotation })])).then(() => fit())
}

// Image > Crop: the canvas cropped to the selection's bounds.
export function cropToSelection(): void {
  const doc = store.doc
  const sel = doc?.selection
  if (!doc || !sel) return
  recordStep('Crop', { kind: 'cropToSelection' })
  void guarded(() => doc.commit('Crop', [op('canvas.crop', '', { x: sel.x, y: sel.y, w: sel.w, h: sel.h })])).then(() => fit())
}

// Edit > Transform > Rotate / Flip: exact quarter turns and flips of the layer (or of
// the selected pixels) about the centre of its bounds, rounded so pixel centres land
// on pixel centres; sampled nearest, so no pixel changes value.
export function transformPreset(kind: 'cw90' | 'ccw90' | '180' | 'flip_h' | 'flip_v'): void {
  const doc = store.doc
  if (!doc) return
  const refuse: LockName[] = doc.selection ? ['pixels', 'position', 'transparent'] : ['position']
  const layer = guardLayer(doc, { group: 'transform it', locks: { verb: 'transform it', refuse } })
  if (!layer || !ownsPixels(layer)) return
  const b = doc.selection && !layer.shape ? intersect(doc.selection, layer.bounds) : layer.bounds
  if (b.w <= 0 || b.h <= 0) return
  const sx = 2 * b.x + b.w
  const sy = 2 * b.y + b.h
  const matrices = {
    flip_h: [-1, 0, 0, 1, sx, 0],
    flip_v: [1, 0, 0, -1, 0, sy],
    '180': [-1, 0, 0, -1, sx, sy],
    cw90: [0, 1, -1, 0, Math.round((sx + sy) / 2), Math.round((sy - sx) / 2)],
    ccw90: [0, -1, 1, 0, Math.round((sx - sy) / 2), Math.round((sx + sy) / 2)],
  } as const
  const labels = { flip_h: 'Flip Horizontal', flip_v: 'Flip Vertical', '180': 'Rotate 180°', cw90: 'Rotate 90° Clockwise', ccw90: 'Rotate 90° Counter Clockwise' }
  const fill = doc.selection ? backgroundFill(doc, layer.id) : null
  void guarded(() => doc.commit(labels[kind], [op('layer.transform', layer.id, { matrix: [...matrices[kind]], resample: 'nearest', ...(fill ? { fill } : {}) })]))
}

export function beginTransform(): void {
  const doc = store.doc
  if (!doc) return
  const refuse: LockName[] = doc.selection ? ['pixels', 'position', 'transparent'] : ['position']
  const layer = guardLayer(doc, { group: 'transform it', locks: { verb: 'transform it', refuse } })
  if (!layer) return
  if (!ownsPixels(layer)) {
    store.set({ status: 'Could not transform it because the target layer is an adjustment layer.' })
    return
  }
  if (layer.bounds.w <= 0 || layer.bounds.h <= 0) {
    store.set({ status: 'Could not use Free Transform because the layer is empty.' })
    return
  }
  // With a selection only the selected pixels transform (a shape layer ignores it).
  const sel = doc.selection && !layer.shape ? doc.selection : null
  const bounds = sel ? intersect(sel, layer.bounds) : { ...layer.bounds }
  if (bounds.w <= 0 || bounds.h <= 0) {
    store.set({ status: 'Could not complete the Free Transform command because the selected area is empty.' })
    return
  }
  store.set({ transform: { layerId: layer.id, bounds, sx: 1, sy: 1, angle: 0, tx: 0, ty: 0, ...(sel ? { selection: true } : {}) }, menu: null })
  if (sel) doc.display.setFloat({ dx: 0, dy: 0, fill: backgroundFill(doc, layer.id), inverse: [1, 0, 0, 1, 0, 0] })
  viewport.invalidate()
}

// Select > Transform Selection: the Free Transform box on the selection; the ants
// follow live (the display's selection matrix) and the commit moves only the selection.
export function beginTransformSelection(): void {
  const doc = store.doc
  const sel = doc?.selection
  if (!doc || !sel || doc.quickMask) return
  store.set({ transform: { layerId: '', bounds: { ...sel }, sx: 1, sy: 1, angle: 0, tx: 0, ty: 0, outline: true }, menu: null })
  viewport.invalidate()
}

function clearTransformPreview(doc: DocumentSession, current: { readonly layerId: string; readonly selection?: boolean; readonly outline?: boolean }): void {
  if (current.outline) return
  if (current.selection) doc.display.setFloat(null)
  else doc.display.setTransform(current.layerId, null)
}

type TransformState = NonNullable<typeof store.state.transform>

// The Free Transform's map: the quad's homography once there is one (null when the
// quad is degenerate), else the parts' affine matrix.
export function transformHomography(t: TransformState): Homography | null {
  if (t.quad) return homography(rectQuad(t.bounds), t.quad)
  const m = forward(t)
  return [m[0], m[2], m[4], m[1], m[3], m[5], 0, 0, 1]
}

// The affine matrix when the map is one (a parallelogram quad, or no quad).
export function transformAffine(t: TransformState): Affine | null {
  if (!t.quad) return forward(t)
  const h = transformHomography(t)
  return h && isAffine(h) ? toAffine(h) : null
}

function previewTransform(doc: DocumentSession, next: TransformState): void {
  if (next.outline) return // the frame reads the matrix from the store
  const affine = transformAffine(next)
  if (next.selection) {
    const inverse = affine ? invert(affine) : null
    if (inverse) doc.display.setFloat({ dx: 0, dy: 0, fill: backgroundFill(doc, next.layerId), inverse })
    return
  }
  const h = transformHomography(next)
  const inverse = h ? displayInverse(h) : null
  if (inverse) doc.display.setTransform(next.layerId, isAffine(h!) ? inverse.slice(0, 6) : inverse, true)
}

export function updateTransform(parts: TransformParts): void {
  const doc = store.doc
  const current = store.state.transform
  if (!doc || !current) return
  const next = { ...current, ...parts, layerId: current.layerId }
  store.set({ transform: next })
  previewTransform(doc, next)
  viewport.invalidate()
}

// Skew / Distort / Perspective edits: the box becomes (or stays) a quadrilateral.
export function updateQuad(quad: Quad): void {
  const doc = store.doc
  const current = store.state.transform
  if (!doc || !current) return
  const next = { ...current, quad }
  if (!transformHomography(next)) return
  store.set({ transform: next })
  previewTransform(doc, next)
  viewport.invalidate()
}

// Edit > Transform > Scale / Rotate / Skew / Distort / Perspective: Free Transform in
// that mode (Scale and Rotate are the plain box).
export function transformMode(mode: QuadMode | null): void {
  if (!store.state.transform) beginTransform()
  const current = store.state.transform
  if (!current) return
  if (mode && mode !== 'skew' && (current.selection || current.outline)) {
    store.set({ status: 'Distort and Perspective transform whole layers; deselect first.' })
    return
  }
  const { mode: _old, ...rest } = current
  store.set({ transform: mode ? { ...rest, mode } : rest })
  viewport.invalidate()
}

export function cancelTransform(): void {
  const doc = store.doc
  const current = store.state.transform
  store.set({ transform: null })
  if (doc && current) clearTransformPreview(doc, current)
  viewport.invalidate()
}

export function commitTransform(): void {
  const doc = store.doc
  const current = store.state.transform
  if (!doc || !current) return
  store.set({ transform: null })
  const h = transformHomography(current)
  const affine = transformAffine(current)
  const m = affine ?? [1, 0, 0, 1, 0, 0]
  const identity = !h || (!!affine && m.every((v, i) => Math.abs(v - [1, 0, 0, 1, 0, 0][i]!) < 1e-9))
  if (identity) {
    clearTransformPreview(doc, current)
    viewport.invalidate()
    return
  }
  if (current.outline) {
    void guarded(() => doc.commit('Transform Selection', [op('selection.transform', '', { matrix: [...m], resample: 'bilinear' })])).finally(() => viewport.invalidate())
    return
  }
  const fill = current.selection ? backgroundFill(doc, current.layerId) : null
  // A non-affine quad sends the 3x3 matrix (protocol §5.5).
  const matrix = affine ? [...m] : [...h!]
  const label = current.mode === 'skew' ? 'Skew' : current.mode === 'distort' ? 'Distort' : current.mode === 'perspective' ? 'Perspective' : 'Free Transform'
  void guarded(() =>
    doc.commit(label, [op('layer.transform', current.layerId, { matrix, resample: 'bicubic', ...(fill ? { fill } : {}) })], {
      onApply: () => clearTransformPreview(doc, current),
    }),
  ).finally(() => {
    clearTransformPreview(doc, current)
    viewport.invalidate()
  })
}

// Edit > Fade (⇧⌘F): the last History step's result faded toward the state before it
// (protocol §5.15). Previews commit "Fade <step>" and amend it, so the dialog leaves
// one step, or none after Cancel (which undoes it).
export function fadeTarget(): { step: number; label: string; layer: string } | null {
  const doc = store.doc
  if (!doc || doc.historyCursor < 1) return null
  const entry = doc.history[doc.historyCursor - 1]!
  if (entry.label.startsWith('Fade ')) return null
  return { step: doc.historyCursor, label: entry.label || 'Edit', layer: doc.activeLayerId }
}

export function previewFade(target: { step: number; label: string; layer: string }, opacity: number, mode: BlendMode, first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  return guarded(() => doc.commit(`Fade ${target.label}`, [op('history.fade', target.layer, { step: target.step, opacity: Math.round(opacity * 100) / 100, mode })], { amend: !first })).then(() => viewport.invalidate())
}

// Quick Selection (protocol §5.6): the stroke so far, re-sent while dragging; the
// first call is a new History step and the rest amend it.
export function quickSelect(dabs: readonly number[], size: number, mode: 'replace' | 'add' | 'subtract' | 'intersect', first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const sample = store.state.wand.allLayers ? 'composite' : 'layer'
  return guarded(() => doc.commit('Quick Selection', [op('selection.quick', doc.activeLayerId, { size, dabs, mode, sample })], { amend: !first })).then(() => viewport.invalidate())
}

// Ruler tool > Straighten Layer: rotates the active layer about the canvas centre so
// the measured line becomes horizontal (vertical when it is steeper than 45°), as
// Photoshop does, with a bicubic layer.transform.
export function straightenLayer(): void {
  const doc = store.doc
  const r = store.state.ruler
  if (!doc || !r) return
  const layer = guardLayer(doc, { group: 'straighten it', locks: { verb: 'straighten it', refuse: ['position'] } })
  if (!layer || !ownsPixels(layer)) return
  const a = Math.atan2(r.y1 - r.y0, r.x1 - r.x0)
  const phi = Math.round(a / (Math.PI / 2)) * (Math.PI / 2) - a
  if (Math.abs(phi) < 1e-6) return
  const cx = doc.snapshot.width / 2
  const cy = doc.snapshot.height / 2
  const c = Math.cos(phi)
  const s = Math.sin(phi)
  const matrix = [c, s, -s, c, cx - (c * cx - s * cy), cy - (s * cx + c * cy)]
  store.set({ ruler: null })
  void guarded(() => doc.commit('Straighten Layer', [op('layer.transform', layer.id, { matrix, resample: 'bicubic' })])).finally(() => viewport.invalidate())
}

// Select > Grow / Similar: adds the adjacent (or all) pixels within the Magic Wand's
// tolerance of the selection's colours (protocol §5.6).
export function growSelection(similar: boolean): void {
  const doc = store.doc
  if (!doc || !doc.selection) return
  const { tolerance, allLayers } = store.state.wand
  const args: OpArgs['selection.grow'] = { tolerance, similar, sample: allLayers ? 'composite' : 'layer' }
  void guarded(() => doc.commit(similar ? 'Similar' : 'Grow', [op('selection.grow', doc.activeLayerId, args)])).finally(() => viewport.invalidate())
}

// Layer > Create / Release Clipping Mask (⌥⌘G): toggles the active layer's clipping
// to the layer below.
export function toggleClippingMask(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (layer.kind === 'group') {
    store.set({ status: 'Could not create the clipping mask because the layer is a group.' })
    return
  }
  const clipped = !layer.clipped
  void guarded(() => doc.commit(clipped ? 'Create Clipping Mask' : 'Release Clipping Mask', [op('layer.clip.set', layer.id, { clipped })])).finally(() => viewport.invalidate())
}

export function nudge(dx: number, dy: number): void {
  const doc = store.doc
  if (!doc || lockBlocks(doc, ['position'], 'use the move tool')) return
  void guarded(() => doc.commit('Nudge', doc.selectedTop.map((id) => op('layer.translate', id, { dx, dy }))))
}

export function zoomTo(percent: number): void {
  const doc = store.doc
  if (!doc || !Number.isFinite(percent) || percent <= 0) return
  zoomAt(percent / 100 / doc.view.zoom)
}

export function brushKey(): 'brush' | 'eraser' {
  return store.state.tool === 'eraser' || store.state.tool === 'backgroundEraser' ? 'eraser' : 'brush'
}

export function adjustBrush(patch: Partial<{ size: number; hardness: number; opacity: number; flow: number; angle: number; roundness: number; spacing: number }>): void {
  const key = brushKey()
  store.set((s) => {
    const current = s[key]
    const next = { ...current, ...patch }
    next.size = Math.round(Math.min(2500, Math.max(1, next.size)))
    next.hardness = Math.min(1, Math.max(0, next.hardness))
    next.opacity = Math.min(1, Math.max(0.01, next.opacity))
    next.flow = Math.min(1, Math.max(0.01, next.flow))
    next.angle = Math.min(180, Math.max(-180, next.angle))
    next.roundness = Math.min(1, Math.max(0.01, next.roundness))
    next.spacing = Math.min(10, Math.max(0.01, next.spacing))
    return { [key]: next } as Partial<typeof s>
  })
  viewport.invalidate()
}

export function benchmarkReload(runs = 10, trace = false): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    if (trace) perf.enableLog(true)
    const results: number[] = []
    let bytes = 0
    for (let i = 0; i < runs; i++) {
      const r = await doc.reloadLayers()
      results.push(r.ms)
      bytes = r.bytes
    }
    if (trace) perf.enableLog(false)
    viewport.invalidate()
    const sorted = [...results].sort((a, b) => a - b)
    const p50 = sorted[Math.floor(sorted.length / 2)]!
    const line = { runs, bytes, msP50: +p50.toFixed(1), msMin: +sorted[0]!.toFixed(1), msMax: +sorted[sorted.length - 1]!.toFixed(1), MBps: +(bytes / 1e6 / (p50 / 1000)).toFixed(0) }
    console.log(`[bench] reload ${JSON.stringify(line)}`)
    store.set({ status: `Reload ×${runs}: p50 ${line.msP50} ms for ${(bytes / 2 ** 20).toFixed(0)} MiB (${line.MBps} MB/s)` })
  }) as Promise<void>
}

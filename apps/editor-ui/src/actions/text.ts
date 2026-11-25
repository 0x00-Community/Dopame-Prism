import { antialiasPatch, fontString, render, type TextSpec } from '../paint/text.ts'
import type { TextWarp } from '../model/geometry/warpStyles.ts'

import { store, type ToolId } from '../state/store.ts'
import { op, type EditOp } from '../model/ops.ts'
import { viewport, guarded } from './internal.ts'
import { call } from '../platform/rpc.ts'
import type { Subpath } from '../model/types.ts'
import { notify } from '../state/notify.ts'

export function setTool(tool: ToolId): void {
  const doc = store.doc
  const edit = store.state.textEdit
  if (edit && tool !== (edit.mask ? 'typeMask' : 'type')) commitText()
  store.set({ tool, menu: null, draft: null, crop: tool === 'crop' && doc ? { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height } : null })
  viewport.invalidate()
}

export function beginText(x: number, y: number, box?: { w: number; h: number }, mask = false): void {
  const doc = store.doc
  if (!doc) return
  const t = store.state.typeSettings
  const spec: TextSpec = {
    content: '',
    font: fontString(t.family, t.style),
    size: t.size,
    color: store.state.fg,
    x: Math.round(x),
    y: Math.round(y),
    align: t.align,
    leading: t.leading ?? Math.round(t.size * 1.2),
    ...antialiasPatch(t.aa ?? 'sharp'),
    ...(box ? { box } : {}),
    ...(t.tracking ? { tracking: t.tracking } : {}),
    ...(box && t.justify ? { justify: true } : {}),
    ...(!box && t.vertical ? { vertical: true } : {}),
  }
  store.set({ textEdit: { layerId: null, spec, ...(mask ? { mask: true } : {}) } })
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
  if (edit.mask) {
    const { rect, rgba } = render(edit.spec)
    store.set({ textEdit: null })
    void guarded(() => doc.commit('Type Mask', [op('selection.from_bitmap', '', { mode: 'replace', rect, binary_index: 0 })], { bin: rgba })).finally(() => viewport.invalidate())
    return
  }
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

export function restyleTextLayer(id: string, patch: Partial<TextSpec>, label = 'Character'): void {
  const doc = store.doc
  const node = doc?.layers.find((n) => n.id === id)
  if (!doc || !node?.text) return
  const spec = { ...node.text, ...patch }
  if (JSON.stringify(spec) === JSON.stringify(node.text)) return
  const { rect, rgba } = render(spec)
  void guarded(() => doc.commit(label, [op('text.update', id, { text: spec, rect, binary_index: 0 })], { bin: rgba })).finally(() => viewport.invalidate())
}

export function rasterizeType(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  const kind = doc?.layers.find((n) => n.id === id)?.kind
  if (!doc || !id || (kind !== 'text' && kind !== 'shape' && kind !== 'fill' && kind !== 'smart')) return
  const label = kind === 'shape' ? 'Rasterize Shape' : kind === 'fill' ? 'Rasterize Fill Content' : kind === 'smart' ? 'Rasterize Smart Object' : 'Rasterize Type'
  void guarded(() => doc.commit(label, [op('layer.rasterize', id, {})]))
}

export const CONVERTIBLE: ReadonlySet<string> = new Set(['raster', 'text', 'shape', 'fill'])

export function convertToSmartObject(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  const layer = doc?.layers.find((n) => n.id === id)
  if (!doc || !id || !layer) return
  if (!CONVERTIBLE.has(layer.kind)) {
    notify('refusal', layer.kind === 'smart' ? 'The layer is already a smart object.' : 'Groups and adjustment layers cannot become smart objects yet.')
    return
  }
  void guarded(() => doc.commit('Convert to Smart Object', [op('layer.smart.convert', id, {})]))
}

export function warpTextEdit(id: string, warp: TextWarp): { edit: EditOp; bin: Uint8Array } | null {
  const node = store.doc?.layers.find((n) => n.id === id)
  if (!node?.text) return null
  const spec: TextSpec = { ...node.text, warp }
  const { rect, rgba } = render(spec)
  return { edit: op('text.update', id, { text: spec, rect, binary_index: 0 }), bin: rgba }
}

export function updateAllTextLayers(): void {
  const doc = store.doc
  if (!doc) return
  const ops: EditOp[] = []
  const bins: Uint8Array[] = []
  for (const node of doc.layers) {
    if (!node.text) continue
    const { rect, rgba } = render(node.text)
    ops.push(op('text.update', node.id, { text: node.text, rect, binary_index: bins.length }))
    bins.push(rgba)
  }
  if (ops.length === 0) return
  const bin = bins.length === 1 ? bins[0]! : container(bins)
  void guarded(() => doc.commit('Update All Text Layers', ops, { bin })).finally(() => viewport.invalidate())
}

function container(parts: readonly Uint8Array[]): Uint8Array {
  const size = 4 + parts.reduce((n, p) => n + 4 + p.byteLength, 0)
  const out = new Uint8Array(size)
  const view = new DataView(out.buffer)
  view.setUint32(0, parts.length, true)
  let pos = 4
  for (const p of parts) {
    view.setUint32(pos, p.byteLength, true)
    out.set(p, pos + 4)
    pos += 4 + p.byteLength
  }
  return out
}

const LOREM =
  'Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat.'

export function pasteLoremIpsum(): void {
  const edit = store.state.textEdit
  if (!edit) return
  updateText({ content: edit.spec.content + LOREM })
}

export function toggleTextOrientation(): void {
  const vertical = !store.state.typeSettings.vertical
  store.set((s) => ({ typeSettings: { ...s.typeSettings, vertical } }))
  const edit = store.state.textEdit
  if (edit && !edit.spec.box) {
    updateText({ vertical })
    return
  }
  const layer = store.doc?.activeLayer
  if (layer?.kind === 'text' && layer.text && !layer.text.box) restyleTextLayer(layer.id, { vertical }, vertical ? 'Vertical Orientation' : 'Horizontal Orientation')
}

async function traceText(id: string): Promise<{ subpaths: Subpath[]; color: readonly [number, number, number] } | null> {
  const node = store.doc?.layers.find((n) => n.id === id)
  if (!node?.text) return null
  const { rect, rgba } = render(node.text)
  if (rect.w <= 0 || rect.h <= 0) return null
  const reply = await call<{ subpaths: Subpath[] }>('path.trace', { rect, tolerance: 0.5 }, { bin: rgba })
  const subpaths = reply.result.subpaths
  return subpaths.length ? { subpaths, color: [node.text.color[0], node.text.color[1], node.text.color[2]] } : null
}

export function createWorkPathFromText(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  if (!doc || !id) return
  void guarded(async () => {
    const traced = await traceText(id)
    if (!traced) {
      notify('refusal', 'The type layer has no visible glyphs to trace.')
      return
    }
    const before = new Set((doc.snapshot.paths ?? []).map((p) => p.id))
    await doc.commit('Create Work Path', [op('path.set', '', { name: 'Work Path', subpaths: traced.subpaths })])
    const made = (doc.snapshot.paths ?? []).find((p) => !before.has(p.id))?.id
    store.set({ activePath: made ?? null, penSubpath: null })
    viewport.invalidate()
  })
}

export function convertTextToShape(id = store.doc?.activeLayerId): void {
  const doc = store.doc
  const node = doc?.layers.find((n) => n.id === id)
  if (!doc || !id || !node?.text) return
  void guarded(async () => {
    const traced = await traceText(id)
    if (!traced) {
      notify('refusal', 'The type layer has no visible glyphs to trace.')
      return
    }
    const index = doc.layers.findIndex((n) => n.id === id)
    const fill = { kind: 'solid' as const, color: traced.color }
    await doc.commit('Convert to Shape', [
      op('fill_layer.create', '', { fill, name: node.name, index, vector_mask: { subpaths: traced.subpaths } }),
      op('layer.delete', id, {}),
    ])
    viewport.invalidate()
  })
}


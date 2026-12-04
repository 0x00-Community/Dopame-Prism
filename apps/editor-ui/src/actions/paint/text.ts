import { antialiasPatch, fontString, needsPagePixels, render, type TextSpec } from '../../paint/text.ts'
import { applyToAll, applyToRange, editContent, RUN_KEYS, type RunStyle } from '../../model/textRuns.ts'
import type { TextWarp } from '../../model/geometry/warpStyles.ts'
import type { TextPath } from '../../model/types.ts'

import { isTypeMaskTool, isTypeTool, store, type ToolId } from '../../state/store.ts'
import type { SelectionDraft } from '../../state/slices/modal.ts'
import { op, type EditOp } from '../../model/ops.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { call } from '../../platform/rpc.ts'
import type { Subpath } from '../../model/types.ts'
import { notify } from '../../state/notify.ts'
import { insertSlot } from '../../model/layerTree.ts'

function draftTool(draft: SelectionDraft | null): ToolId | null {
  if (draft?.kind !== 'polygon') return null
  return draft.magnetic ? 'magneticLasso' : 'polygon'
}

export function setTool(tool: ToolId): void {
  const doc = store.doc
  const { textEdit: edit, tool: was, draft, crop } = store.state
  if (edit && (!isTypeTool(tool) || isTypeMaskTool(tool) !== !!edit.mask)) commitText()
  const resumed = was !== tool
  const keepDraft = resumed && draftTool(draft) === tool ? draft : null
  const full = doc ? { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height } : null
  const nextCrop = tool !== 'crop' ? null : resumed && crop ? crop : full
  store.set({ tool, menu: null, draft: keepDraft, crop: nextCrop })
  viewport.invalidate()
}

export function beginText(x: number, y: number, box?: { w: number; h: number }, mask = false, vertical = false, path?: TextPath): void {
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
    ...(path ? { path } : {}),
    ...(t.tracking ? { tracking: t.tracking } : {}),
    ...((box || path?.mode === 'in') && t.justify ? { justify: true } : {}),
    ...(vertical ? { vertical: true } : {}),
    ...t.character,
    ...t.paragraph,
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
  const { content, ...rest } = patch
  const typed = content !== undefined ? editContent(edit.spec, content) : edit.spec
  store.set({ textEdit: { ...edit, spec: { ...typed, ...rest } } })
}

export function splitCharacterPatch(patch: Partial<TextSpec> & RunStyle): { character: RunStyle; paragraph: Partial<TextSpec> } {
  const character: Record<string, unknown> = {}
  const paragraph: Record<string, unknown> = {}
  for (const [k, v] of Object.entries(patch)) ((RUN_KEYS as readonly string[]).includes(k) ? character : paragraph)[k] = v
  return { character: character as RunStyle, paragraph: paragraph as Partial<TextSpec> }
}

export function styleText(patch: Partial<TextSpec> & RunStyle): void {
  const edit = store.state.textEdit
  if (!edit) return
  const { character, paragraph } = splitCharacterPatch(patch)
  const sel = edit.sel
  const ranged = !!sel && sel[1] > sel[0]
  const pair = !ranged && !!sel && sel[0] > 0 && typeof character.kerning === 'number' && Object.keys(character).length === 1
  const styled = ranged
    ? applyToRange(edit.spec, sel[0], sel[1], character)
    : pair
      ? applyToRange(edit.spec, sel[0] - 1, sel[0], character)
      : applyToAll(edit.spec, character)
  const { leading: _leading, ...withoutLeading } = paragraph
  store.set({ textEdit: { ...edit, spec: { ...styled, ...(ranged ? withoutLeading : paragraph) } } })
}

export function setTextSelection(start: number, end: number): void {
  const edit = store.state.textEdit
  if (!edit || (edit.sel && edit.sel[0] === start && edit.sel[1] === end)) return
  store.set({ textEdit: { ...edit, sel: [start, end] } })
}

export async function textOp(kind: 'text.create' | 'text.update', target: string, spec: TextSpec, extra: Record<string, unknown> = {}): Promise<{ edit: EditOp; bin?: Uint8Array }> {
  if (!needsPagePixels(spec)) return { edit: op(kind, target, { ...extra, text: spec }) }
  const { rect, rgba } = await render(spec)
  return { edit: op(kind, target, { ...extra, text: spec, rect, binary_index: 0 }), bin: rgba }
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
    store.set({ textEdit: null })
    void guarded(async () => {
      const { rect, rgba } = await render(edit.spec)
      await doc.commit('Type Mask', [op('selection.from_bitmap', '', { mode: 'replace', rect, binary_index: 0 })], { bin: rgba })
    }).finally(() => viewport.invalidate())
    return
  }
  const name = edit.spec.content.split('\n')[0]!.slice(0, 40)
  const node = edit.layerId ? doc.layers.find((n) => n.id === edit.layerId) : undefined
  const autoNamed = node?.text && node.name === node.text.content.split('\n')[0]!.slice(0, 40)
  store.set({ textEdit: null })
  const label = edit.layerId ? 'Edit Type Layer' : 'Type Layer'
  void guarded(async () => {
    const made = edit.layerId ? await textOp('text.update', edit.layerId, edit.spec) : await textOp('text.create', '', edit.spec, { name, ...insertSlot(doc.layers, doc.activeLayerId) })
    const ops = autoNamed && node.name !== name ? [made.edit, op('layer.rename', edit.layerId!, { name })] : [made.edit]
    await doc.commit(label, ops, { ...(made.bin ? { bin: made.bin } : {}), onApply: () => doc.display.setHidden(null) })
  }).finally(() => {
    doc.display.setHidden(null)
    viewport.invalidate()
  })
}

export function restyleTextLayer(id: string, patch: Partial<TextSpec> & RunStyle, label = 'Character'): void {
  const doc = store.doc
  const node = doc?.layers.find((n) => n.id === id)
  if (!doc || !node?.text) return
  const { character, paragraph } = splitCharacterPatch(patch)
  const spec = { ...applyToAll(node.text, character), ...paragraph }
  if (JSON.stringify(spec) === JSON.stringify(node.text)) return
  void guarded(async () => {
    const made = await textOp('text.update', id, spec)
    await doc.commit(label, [made.edit], made.bin ? { bin: made.bin } : {})
  }).finally(() => viewport.invalidate())
}

export function restyleSelectedText(patchFor: (spec: TextSpec) => Partial<TextSpec> & RunStyle, label: string): void {
  const doc = store.doc
  if (!doc) return
  const nodes = doc.layers.filter((n) => n.kind === 'text' && n.text && (doc.selectedIds.has(n.id) || n.id === doc.activeLayerId))
  const changes = nodes.flatMap((n) => {
    const { character, paragraph } = splitCharacterPatch(patchFor(n.text!))
    const spec = { ...applyToAll(n.text!, character), ...paragraph }
    return JSON.stringify(spec) === JSON.stringify(n.text) ? [] : [{ id: n.id, spec }]
  })
  if (changes.length === 0) return
  void guarded(async () => {
    const { ops, bin } = await textUpdates(changes)
    await doc.commit(label, ops, bin ? { bin } : {})
  }).finally(() => viewport.invalidate())
}

export async function textUpdates(changes: readonly { readonly id: string; readonly spec: TextSpec }[], binBase = 0): Promise<{ ops: EditOp[]; bins: Uint8Array[]; bin?: Uint8Array }> {
  const ops: EditOp[] = []
  const bins: Uint8Array[] = []
  for (const c of changes) {
    if (!needsPagePixels(c.spec)) {
      ops.push(op('text.update', c.id, { text: c.spec }))
      continue
    }
    const { rect, rgba } = await render(c.spec)
    ops.push(op('text.update', c.id, { text: c.spec, rect, binary_index: binBase + bins.length }))
    bins.push(rgba)
  }
  const bin = bins.length === 0 ? undefined : bins.length === 1 ? bins[0]! : container(bins)
  return { ops, bins, ...(bin ? { bin } : {}) }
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

export async function warpTextEdit(id: string, warp: TextWarp): Promise<{ edit: EditOp; bin?: Uint8Array } | null> {
  const node = store.doc?.layers.find((n) => n.id === id)
  if (!node?.text) return null
  return textOp('text.update', id, { ...node.text, warp })
}

export function updateAllTextLayers(): void {
  const doc = store.doc
  if (!doc) return
  void guarded(async () => {
    const ops: EditOp[] = []
    const bins: Uint8Array[] = []
    for (const node of doc.layers) {
      if (!node.text) continue
      if (!needsPagePixels(node.text)) {
        ops.push(op('text.update', node.id, { text: node.text }))
        continue
      }
      const { rect, rgba } = await render(node.text)
      ops.push(op('text.update', node.id, { text: node.text, rect, binary_index: bins.length }))
      bins.push(rgba)
    }
    if (ops.length === 0) return
    const bin = bins.length === 0 ? undefined : bins.length === 1 ? bins[0]! : container(bins)
    await doc.commit('Update All Text Layers', ops, bin ? { bin } : {})
  }).finally(() => viewport.invalidate())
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

const ORIENTATION_PAIR: Partial<Record<ToolId, ToolId>> = { type: 'verticalType', verticalType: 'type', typeMask: 'verticalTypeMask', verticalTypeMask: 'typeMask' }

export function toggleTextOrientation(): void {
  const edit = store.state.textEdit
  if (edit) {
    updateText({ vertical: !edit.spec.vertical })
    return
  }
  const layer = store.doc?.activeLayer
  if (layer?.kind === 'text' && layer.text) {
    const vertical = !layer.text.vertical
    restyleTextLayer(layer.id, { vertical }, vertical ? 'Vertical Orientation' : 'Horizontal Orientation')
    return
  }
  const next = ORIENTATION_PAIR[store.state.tool]
  if (!next) return
  store.set((s) => ({ groupTool: { ...s.groupTool, type: next } }))
  setTool(next)
}

async function traceText(id: string): Promise<{ subpaths: Subpath[]; color: readonly [number, number, number] } | null> {
  const node = store.doc?.layers.find((n) => n.id === id)
  if (!node?.text) return null
  const { rect, rgba } = await render(node.text)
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


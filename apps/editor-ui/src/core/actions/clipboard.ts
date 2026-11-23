import { intersect } from '../rect.ts'
import { isGroup, ownsPixels } from '../layerTree.ts'
import type { DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import { op } from '../ops.ts'
import type { Rect } from '../types.ts'
import { lockBlocks, guarded, layerIndex, backgroundFill } from './internal.ts'
import { duplicateLayer } from './layers.ts'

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

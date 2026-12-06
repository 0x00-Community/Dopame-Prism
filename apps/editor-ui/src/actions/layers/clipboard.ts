import { intersect } from '../../model/rect.ts'
import { bitDepth } from '../../model/colorProfile.ts'
import { maskClipPixels, type ClipPixels } from '../../model/clipPixels.ts'
import { isGroup, ownsPixels } from '../../model/layerTree.ts'
import { viaCopyPlan } from '../../model/viaCopy.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { Rect } from '../../model/types.ts'
import { lockBlocks, guarded, layerIndex, backgroundFill } from '../core/internal.ts'
import { duplicateLayer } from './layers.ts'
import { notify } from '../../state/notify.ts'

let clipboard: { readonly rect: Rect; readonly pixels: ClipPixels } | null = null

async function selectedPixels(doc: DocumentSession, merged: boolean): Promise<{ rect: Rect; pixels: ClipPixels } | null> {
  const mask = doc.mask
  const layer = doc.activeLayer
  const canvas = { x: 0, y: 0, w: doc.snapshot.width, h: doc.snapshot.height }
  const rect = intersect(mask ? mask.rect : merged || !layer ? canvas : layer.bounds, canvas)
  if (rect.w <= 0 || rect.h <= 0) return null
  const source = merged || !layer ? null : layer.id
  const pixels: ClipPixels =
    bitDepth(doc.snapshot.color) === 16
      ? { depth: 16, bytes: await doc.readPlanes(rect, source) }
      : { depth: 8, bytes: source ? await doc.readLayer(source, rect) : await doc.readComposite(rect, 0) }
  return maskClipPixels(pixels, mask ? mask.bytes : null, rect.w * rect.h) ? { rect, pixels } : null
}

export async function copySelection(merged = false): Promise<boolean> {
  const doc = store.doc
  if (!doc) return false
  const layer = doc.activeLayer
  if (!merged && (!layer || !ownsPixels(layer) || isGroup(layer))) {
    notify('refusal', 'Could not complete the Copy command because the target layer has no pixels.')
    return false
  }
  const got = await selectedPixels(doc, merged)
  if (!got) {
    notify('refusal', 'Could not complete the Copy command because the selected area is empty.')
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

export type PasteKind = 'paste' | 'in_place' | 'into' | 'outside'

const PASTE_LABELS: Record<PasteKind, string> = { paste: 'Paste', in_place: 'Paste in Place', into: 'Paste Into', outside: 'Paste Outside' }

export function paste(kind: PasteKind = 'paste'): void {
  const doc = store.doc
  if (!doc) return
  if (!clipboard) {
    notify('refusal', 'Nothing to paste: copy pixels first (⌘C).')
    return
  }
  const masked = kind === 'into' || kind === 'outside'
  const target = doc.mask?.rect
  if (masked && !target) {
    notify('refusal', `Could not complete the ${PASTE_LABELS[kind]} command because there is no selection.`)
    return
  }
  const count = doc.layers.filter((n) => !isGroup(n)).length
  const { pixels } = clipboard
  const rect =
    masked && target
      ? {
          ...clipboard.rect,
          x: Math.round(target.x + (target.w - clipboard.rect.w) / 2),
          y: Math.round(target.y + (target.h - clipboard.rect.h) / 2),
        }
      : clipboard.rect
  const args = {
    rect,
    name: `Layer ${count}`,
    index: layerIndex(doc, doc.activeLayerId) + 1,
    ...(masked ? { mask: kind === 'into' ? ('selection' as const) : ('selection_inverse' as const) } : {}),
    ...(pixels.depth === 16 ? { depth: 16 as const } : {}),
  }
  void guarded(() => doc.commit(PASTE_LABELS[kind], [op('pixels.paste', '', args)], { bin: pixels.bytes }))
}

export function layerViaCopy(cut: boolean): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  const plan = viaCopyPlan(layer.kind, cut, !!doc.selection)
  if (plan.kind === 'none') return
  if (plan.kind === 'duplicate') return duplicateLayer()
  if (plan.kind === 'refuse') return notify('refusal', plan.message)
  if (cut && lockBlocks(doc, ['pixels', 'transparent', 'position'], 'complete the Layer via Cut command')) return
  const count = doc.layers.filter((n) => !isGroup(n)).length
  const fill = cut ? backgroundFill(doc, layer.id) : null
  void guarded(() =>
    doc.commit(cut ? 'Layer via Cut' : 'Layer via Copy', [op('layer.via_copy', layer.id, { name: `Layer ${count}`, ...(cut ? { cut: true } : {}), ...(fill ? { fill } : {}) })]),
  )
}

export function clipboardFull(): boolean {
  return clipboard !== null
}

export function purgeClipboard(): void {
  clipboard = null
}


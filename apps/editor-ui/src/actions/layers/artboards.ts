import { artboardOf, artboardRects, besideArtboard, isArtboard, nextArtboardRect, type ArtboardSide } from '../../model/artboard.ts'
import { op, type OpArgs } from '../../model/ops.ts'
import type { ArtboardBackground, Rect } from '../../model/types.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { notify } from '../../state/notify.ts'
import { releaseAsset, saveAsset } from '../../session/assets.ts'
import { ExportLog, FolderWrites } from '../document/fileWrites.ts'
import { fileSafe } from '../../formats/fileNames.ts'
import { pickFolder } from '../../platform/fileAccess.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'

export interface ArtboardSpec {
  readonly name?: string
  readonly rect: Rect
  readonly background?: ArtboardBackground
  readonly color?: readonly [number, number, number]
  readonly preset?: string
}

function shiftOf(doc: DocumentSession, rects: readonly Rect[]): readonly [number, number] {
  return [Math.max(0, -Math.min(0, ...rects.map((r) => r.x))), Math.max(0, -Math.min(0, ...rects.map((r) => r.y)))]
}


function commitBoards(doc: DocumentSession, label: string, rects: readonly Rect[], ops: ReturnType<typeof op>[]): Promise<void> {
  const shift = shiftOf(doc, rects)
  doc.reshapeShift = shift
  return guarded(async () => {
    await doc.commit(label, ops)
    viewport.invalidate()
  }).finally(() => (doc.reshapeShift = null)) as Promise<void>
}

export function selectedArtboard(doc: DocumentSession | null): string | null {
  if (!doc) return null
  return artboardOf(doc.layers, doc.activeLayerId)?.id ?? null
}

export function createArtboard(spec: ArtboardSpec, layers?: readonly string[]): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  const args: OpArgs['artboard.create'] = {
    rect: spec.rect,
    ...(spec.name ? { name: spec.name } : {}),
    ...(spec.background ? { background: spec.background } : {}),
    ...(spec.color ? { color: spec.color } : {}),
    ...(spec.preset ? { preset: spec.preset } : {}),
    ...(layers?.length ? { layers } : {}),
  }
  return commitBoards(doc, 'New Artboard', [spec.rect], [op('artboard.create', '', args)])
}

export function newArtboard(w: number, h: number, extra: Omit<ArtboardSpec, 'rect'> = {}): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  return createArtboard({ ...extra, rect: nextArtboardRect(doc.layers, w, h) })
}

export function setArtboard(id: string, patch: OpArgs['artboard.set'], label = 'Artboard Options'): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  return commitBoards(doc, label, patch.rect ? [patch.rect] : [], [op('artboard.set', id, patch)])
}

export function moveArtboard(id: string, dx: number, dy: number, onReceipt?: () => void): Promise<void> {
  const doc = store.doc
  const board = doc?.layers.find((n) => n.id === id)
  if (!doc || !isArtboard(board) || (dx === 0 && dy === 0)) return Promise.resolve()
  const r = board.artboard.rect
  const shift = shiftOf(doc, [{ ...r, x: r.x + dx, y: r.y + dy }])
  doc.reshapeShift = shift
  return guarded(async () => {
    await doc.commit('Move Artboard', [op('layer.translate', id, { dx, dy })], onReceipt ? { onApply: onReceipt } : {})
    viewport.invalidate()
  }).finally(() => (doc.reshapeShift = null)) as Promise<void>
}

export function addArtboardBeside(id: string, side: ArtboardSide): Promise<void> {
  const doc = store.doc
  const board = doc?.layers.find((n) => n.id === id)
  if (!doc || !isArtboard(board)) return Promise.resolve()
  const a = board.artboard
  const rect = besideArtboard(a.rect, side, undefined, artboardRects(doc.layers))
  return createArtboard({ rect, background: a.background, color: a.color, ...(a.preset ? { preset: a.preset } : {}) })
}

export function artboardFromGroup(): void {
  const doc = store.doc
  const layer = doc?.activeLayer
  if (!doc || !layer) return
  if (layer.kind !== 'group' || layer.parent_id || layer.artboard) {
    notify('refusal', 'Artboard from Group needs a top-level group that is not an artboard.')
    return
  }
  void guarded(() => doc.commit('Artboard from Group', [op('artboard.create', '', { group: layer.id })])).finally(() => viewport.invalidate())
}

export function artboardFromLayers(): void {
  const doc = store.doc
  if (!doc) return
  const ids = doc.selectedTop.filter((id) => !doc.layers.find((n) => n.id === id)?.artboard)
  if (ids.length === 0) {
    notify('refusal', 'Select the layers to put on the new artboard.')
    return
  }
  void guarded(() => doc.commit('Artboard from Layers', [op('artboard.create', '', { layers: ids })])).finally(() => viewport.invalidate())
}

export function artboardCount(doc: DocumentSession | null): number {
  return doc ? artboardRects(doc.layers).length : 0
}

export function exportArtboardsToFiles(prefix?: string): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const boards = doc.layers.filter(isArtboard).reverse()
    if (boards.length === 0) {
      notify('refusal', 'This document has no artboards.')
      return
    }
    const dir = await pickFolder()
    if (!dir) return
    const out = new FolderWrites()
    const log = new ExportLog()
    let written = 0
    for (const [i, board] of boards.entries()) {
      store.set({ status: `Exporting artboard ${i + 1} of ${boards.length}: ${board.name}` })
      const asset = await doc.exportAsset('png', 100, { layer: board.id, convert_srgb: false, embed_profile: true })
      if (asset.empty) continue
      try {
        const file = await out.file(dir, `${prefix ? `${fileSafe(prefix, 'Artboard')}_` : ''}${fileSafe(board.name, 'Artboard')}.png`)
        if (file) {
          await saveAsset(file, asset)
          log.record(file.name, asset)
          written += 1
        }
      } finally {
        releaseAsset(asset)
      }
    }
    notify('info', `Exported ${written} artboard${written === 1 ? '' : 's'} to ${dir.name}${log.note()}${out.note()}`)
  }) as Promise<void>
}

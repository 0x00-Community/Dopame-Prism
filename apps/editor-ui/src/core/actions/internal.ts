import { effectiveLocks, positionLocked } from '../layerTree.ts'
import { DocumentClosed, type DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import type { EditOp } from '../ops.ts'
import type { LayerNode, LockName } from '../types.ts'

export const viewport = { width: 1, height: 1, dpr: 1, invalidate: () => {} }

function report(error: unknown): void {
  const message = error instanceof Error ? error.message : String(error)
  console.log(`[editor] ${message}`)
  if (error instanceof DocumentClosed) return
  store.set({ status: message })
}

// On the mask only "lock all" applies; on pixels, the listed locks.
export function lockRefusal(doc: DocumentSession, id: string, refuse: readonly LockName[]): boolean {
  const locks = effectiveLocks(doc.layers, id)
  if (doc.channelTarget) return false
  if (locks.all) return true
  if (doc.maskTarget) return false
  return refuse.some((k) => (k === 'position' ? positionLocked(doc.layers, id) : locks[k]))
}

// For commands that bypass guardLayer: shows Photoshop's message and returns true when refused.
export function lockBlocks(doc: DocumentSession, refuse: readonly LockName[], verb: string): boolean {
  const id = doc.activeLayerId
  if (!id || !lockRefusal(doc, id, refuse)) return false
  store.set({ status: `Could not ${verb} because the layer is locked.` })
  return true
}

export function commitLocal(doc: DocumentSession, label: string, ops: EditOp[], layerId: string, mask = false): Promise<void> {
  return doc
    .commit(label, ops, { localLayer: layerId, verify: store.state.hud, localMask: mask })
    .then(() => undefined)
    .catch(async (error: unknown) => {
      report(error)
      await doc.reloadLayers()
    })
}

export async function guarded<T>(work: () => Promise<T>): Promise<T | undefined> {
  try {
    return await work()
  } catch (error) {
    report(error)
    return undefined
  }
}

export function layerIndex(doc: DocumentSession, id: string): number {
  return doc.layers.findIndex((l) => l.id === id)
}

// The top-level nodes, top of the stack first (a group stands for its contents).
export function topLevel(doc: DocumentSession): LayerNode[] {
  return doc.layers.filter((n) => !n.parent_id).reverse()
}

export function channelArg(doc: DocumentSession): { channel?: 'mask' | 'alpha'; channel_id?: string } {
  if (doc.channelTarget) return { channel: 'alpha', channel_id: doc.channelTarget }
  return doc.maskTarget ? { channel: 'mask' } : {}
}

export function backgroundFill(doc: DocumentSession, id: string): [number, number, number, number] | null {
  return doc.layers[0]?.id === id && doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : null
}

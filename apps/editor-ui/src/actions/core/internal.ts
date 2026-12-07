import { effectiveLocks, positionLocked } from '../../model/layerTree.ts'
import { DocumentClosed, type DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import type { EditOp } from '../../model/ops.ts'
import type { LayerNode, LockName } from '../../model/types.ts'
import { notify } from '../../state/notify.ts'
import { RpcError, workerExited } from '../../platform/rpc.ts'
import { WaitingForRestart } from '../../session/queue.ts'

function report(error: unknown): void {
  const message = error instanceof Error ? error.message : String(error)
  console.log(`[editor] ${message}`)
  if (error instanceof DocumentClosed) return
  // The recovery notice says what became of it.
  if (error instanceof WaitingForRestart) return
  if (error instanceof RpcError && error.code === 'CANCELLED') return
  if (workerExited(error)) return
  notify('refusal', error instanceof RpcError && error.details?.reason === 'memory' ? error.reason : message)
}

export function lockRefusal(doc: DocumentSession, id: string, refuse: readonly LockName[]): boolean {
  const locks = effectiveLocks(doc.layers, id)
  if (doc.channelTarget) return false
  if (locks.all) return true
  if (doc.maskTarget) return false
  return refuse.some((k) => (k === 'position' ? positionLocked(doc.layers, id) : locks[k]))
}

export function lockBlocks(doc: DocumentSession, refuse: readonly LockName[], verb: string): boolean {
  const id = doc.activeLayerId
  if (!id || !lockRefusal(doc, id, refuse)) return false
  notify('refusal', `Could not ${verb} because the layer is locked.`)
  return true
}

export function commitLocal(doc: DocumentSession, label: string, ops: EditOp[], layerId: string, mask = false, bin?: Uint8Array): Promise<void> {
  return doc
    .commit(label, ops, { localLayer: layerId, verify: store.state.hud, localMask: mask, ...(bin ? { bin } : {}) })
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

export function topLevel(doc: DocumentSession): LayerNode[] {
  return doc.layers.filter((n) => !n.parent_id).reverse()
}

export function channelArg(doc: DocumentSession): { channel?: 'mask' | 'filter_mask' | 'alpha'; channel_id?: string } {
  if (doc.channelTarget) return { channel: 'alpha', channel_id: doc.channelTarget }
  if (doc.filterMaskTarget) return { channel: 'filter_mask' }
  return doc.maskTarget ? { channel: 'mask' } : {}
}

export function backgroundFill(doc: DocumentSession, id: string): [number, number, number, number] | null {
  return doc.layers[0]?.id === id && doc.layers[0]?.name === 'Background' ? [...store.state.bg, 255] : null
}

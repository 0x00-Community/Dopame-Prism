import type { PurgeKind } from '../state/types.ts'
import { call } from '../platform/rpc.ts'
import { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import { purgeClipboard } from './clipboard.ts'
import { guarded } from './internal.ts'

export function askPurge(kind: PurgeKind): void {
  store.set({ dialog: 'purge', purgeKind: kind })
}

export function purge(kind: PurgeKind): void {
  if (kind !== 'histories') purgeClipboard()
  if (kind === 'clipboard') {
    store.set({ status: 'Purged the clipboard.' })
    return
  }
  const docs = store.state.docs
  void guarded(async () => {
    let steps = 0
    for (const doc of docs) {
      const modified = doc.modified
      const reply = await call<{ purged: number }>('history.purge', { document_id: doc.id })
      steps += reply.result.purged
      await doc.refreshHistory()
      doc.keepModified(modified)
    }
    store.set({ status: `Purged ${steps} history states from ${docs.length} document${docs.length === 1 ? '' : 's'}.` })
  })
}

export async function configureHistory(limit: number): Promise<void> {
  DocumentSession.historyLimit = limit
  await call('history.configure', { limit })
  for (const doc of store.state.docs) await doc.refreshHistory()
}


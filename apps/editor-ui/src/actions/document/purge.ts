import type { PurgeKind } from '../../state/types.ts'
import { call } from '../../platform/rpc.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { purgeClipboard } from '../layers/clipboard.ts'
import { guarded } from '../core/internal.ts'
import { formatBytes } from '../../model/memory.ts'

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
    let freed = 0
    for (const doc of docs) {
      const modified = doc.modified
      const reply = await call<{ purged: number; freed_bytes: number }>('history.purge', { document_id: doc.id })
      steps += reply.result.purged
      freed += reply.result.freed_bytes
      await doc.refreshHistory()
      doc.keepModified(modified)
    }
    store.set({ status: `Purged ${steps} history states (${formatBytes(freed)}) from ${docs.length} document${docs.length === 1 ? '' : 's'}.` })
  })
}

export async function configureHistory(limit: number, budgetMiB: number): Promise<void> {
  DocumentSession.historyLimit = limit
  DocumentSession.historyBudget = budgetMiB * 2 ** 20
  const reply = await call<{ automatic_budget_bytes: number }>('history.configure', { limit, budget_bytes: DocumentSession.historyBudget })
  DocumentSession.automaticHistoryBudget = reply.result.automatic_budget_bytes
  for (const doc of store.state.docs) await doc.refreshHistory()
}


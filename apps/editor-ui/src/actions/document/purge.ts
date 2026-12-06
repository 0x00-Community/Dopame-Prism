import type { PurgeKind } from '../../state/types.ts'
import { call } from '../../platform/rpc.ts'
import { HistoryConfig, type HistorySettings } from '../../session/historyConfig.ts'
import { historyConfig, setHistoryConfig } from '../../session/displayFactory.ts'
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

function historySettings(limit: number, budgetMiB: number): HistorySettings {
  return { limit, budgetBytes: budgetMiB * 2 ** 20 }
}

export function installHistory(limit: number, budgetMiB: number): void {
  setHistoryConfig(new HistoryConfig(historySettings(limit, budgetMiB)))
}

export function automaticHistoryBudget(): number {
  return historyConfig().automaticBudget
}

export async function configureHistory(limit: number, budgetMiB: number): Promise<void> {
  await historyConfig().apply(historySettings(limit, budgetMiB))
  for (const doc of store.state.docs) await doc.refreshHistory()
}


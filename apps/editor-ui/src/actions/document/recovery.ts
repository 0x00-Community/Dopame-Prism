import { viewport } from '../../platform/viewport.ts'
import { fit } from '../core/view.ts'
import { setActiveDocument } from '../core/activeDocument.ts'
import { sessionEnv } from '../../session/sessionEnv.ts'
import { call, onDocumentCheck, onWorkerLost } from '../../platform/rpc.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { renameDocUi } from '../../state/docUi.ts'
import type { JournalEntry, Snapshot } from '../../model/types.ts'
import { notify } from '../../state/notify.ts'
import { carryDocState } from '../core/docState.ts'
import { type DocumentBinding, recoveredModified } from '../../session/binding.ts'

interface Recovered extends Snapshot {
  readonly recovery: { readonly restored_revision: number; readonly discarded_bytes: number; readonly tiles: number }
}

let running: Promise<void> | null = null

async function recoverOne(journalId: string, binding?: DocumentBinding): Promise<{ session: DocumentSession; revision: number }> {
  const reply = await call<Recovered>('document.recover', { journal_id: journalId })
  const session = await DocumentSession.fromSnapshot(sessionEnv(), reply.result, binding)
  session.onRedraw = () => viewport.invalidate()
  return { session, revision: reply.result.recovery.restored_revision }
}

export function recoverOpenDocuments(): Promise<void> {
  if (running) return running
  running = (async () => {
    await new Promise((resolve) => setTimeout(resolve, 300))
    const docs = store.state.docs
    const lines: string[] = []
    for (const old of docs) {
      try {
        const { session, revision } = await recoverOne(old.id, old.binding)
        session.view = { ...old.view }
        session.fitted = true
        if (recoveredModified(old.modified, old.snapshot.revision, revision)) session.keepModified(true)
        carryDocState(old, session)
        const active = store.state.activeDoc === old.id ? session.id : store.state.activeDoc
        setActiveDocument(active, (s) => ({ docs: s.docs.map((d) => (d === old ? session : d)), docUi: renameDocUi(s.docUi, old.id, session.id) }), { modals: 'keep' })
        old.close(false)
        const interrupted = await session.settleInterrupted(old)
        lines.push(`“${session.binding.source?.name ?? session.snapshot.name}” at revision ${revision}${interrupted ? ` (“${interrupted.label}” ${interrupted.outcome})` : ''}`)
        console.log(`[recovery] ${old.id} -> ${session.id} revision ${revision} file ${session.binding.source?.name ?? '-'} modified ${session.modified}`)
      } catch (error) {
        lines.push(`“${old.snapshot.name}” could not be recovered: ${String(error)}`)
        console.log(`[recovery] ${old.id} failed: ${String(error)}`)
      }
    }
    if (lines.length > 0) notify('info', `The image engine restarted. Recovered ${lines.join('; ')}. Undo history was not kept.`)
    viewport.invalidate()
  })().finally(() => {
    running = null
  })
  return running
}

export function watchWorker(): void {
  onDocumentCheck((id) => store.state.docs.some((d) => d.id === id))
  onWorkerLost(() => void recoverOpenDocuments())
}

export async function offerRecovery(): Promise<void> {
  const reply = await call<{ journals: JournalEntry[] }>('journal.list', {})
  const open = new Set(store.state.docs.map((d) => d.id))
  const journals = reply.result.journals.filter((j) => !open.has(j.journal_id))
  if (journals.length > 0) store.set({ dialog: 'recover', journals })
  console.log(`[recovery] ${journals.length} journals offered`)
}

export async function recoverJournals(entries: readonly JournalEntry[]): Promise<void> {
  for (const entry of entries) {
    if (!entry.recoverable) continue
    try {
      const { session } = await recoverOne(entry.journal_id)
      setActiveDocument(session.id, (s) => ({ docs: [...s.docs, session] }), { modals: 'end' })
      fit(session)
    } catch (error) {
      notify('refusal', `Could not recover “${entry.name}”: ${String(error)}`, 'app')
    }
  }
  viewport.invalidate()
}

export async function discardJournals(entries: readonly JournalEntry[]): Promise<void> {
  for (const entry of entries) await call('journal.discard', { journal_id: entry.journal_id }).catch(() => undefined)
}

import { viewport } from '../../platform/viewport.ts'
import { fit } from '../core/view.ts'
import { setActiveDocument } from '../core/activeDocument.ts'
import { sessionEnv } from '../../session/sessionEnv.ts'
import { call, onDocumentCheck, onWorkerLost } from '../../platform/rpc.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { renameDocUi } from '../../state/docUi.ts'
import type { JournalCleanup, JournalEntry, JournalHealth, Snapshot } from '../../model/types.ts'
import { notify } from '../../state/notify.ts'
import { cleanupText, damagedText, healthText, recoveredFromDamage } from '../../model/journalHealth.ts'
import { settledText } from '../../model/lostCommit.ts'
import { carryDocState } from '../core/docState.ts'
import { type DocumentBinding, recoveredModified } from '../../session/binding.ts'

interface Recovered extends Snapshot {
  readonly recovery: { readonly restored_revision: number; readonly discarded_bytes: number; readonly tiles: number }
}

let running: Promise<void> | null = null

async function recoverOne(journalId: string, binding?: DocumentBinding, truncate = false): Promise<{ session: DocumentSession; revision: number }> {
  const reply = await call<Recovered>('document.recover', { journal_id: journalId, ...(truncate ? { truncate_corrupt: true } : {}) })
  const session = await DocumentSession.fromSnapshot(sessionEnv(), reply.result, binding)
  session.onRedraw = () => viewport.invalidate()
  return { session, revision: reply.result.recovery.restored_revision }
}

async function recoverKeeping(journalId: string, binding?: DocumentBinding): Promise<{ session: DocumentSession; revision: number; damaged: boolean }> {
  try {
    return { ...(await recoverOne(journalId, binding)), damaged: false }
  } catch (error) {
    if (!recoveredFromDamage(error)) throw error
    return { ...(await recoverOne(journalId, binding, true)), damaged: true }
  }
}

async function journalHealth(): Promise<{ journals: JournalEntry[]; health: JournalHealth | null }> {
  const reply = await call<{ journals: JournalEntry[]; health?: JournalHealth }>('journal.list', {})
  return { journals: reply.result.journals, health: reply.result.health ?? null }
}

function nameOf(id: string): string {
  const doc = store.state.docs.find((d) => d.id === id)
  return doc ? (doc.binding.source?.name ?? doc.snapshot.name) : id
}

export function recoverOpenDocuments(): Promise<void> {
  if (running) return running
  running = (async () => {
    await new Promise((resolve) => setTimeout(resolve, 300))
    const docs = store.state.docs
    const lines: string[] = []
    for (const old of docs) {
      try {
        const { session, revision, damaged } = await recoverKeeping(old.id, old.binding)
        session.view = { ...old.view }
        session.fitted = true
        if (recoveredModified(old.modified, old.snapshot.revision, revision)) session.keepModified(true)
        carryDocState(old, session)
        const active = store.state.activeDoc === old.id ? session.id : store.state.activeDoc
        setActiveDocument(active, (s) => ({ docs: s.docs.map((d) => (d === old ? session : d)), docUi: renameDocUi(s.docUi, old.id, session.id) }), { modals: 'keep' })
        old.close(false)
        const interrupted = await session.settleInterrupted(old)
        const name = session.binding.source?.name ?? session.snapshot.name
        const settled = interrupted.length > 0 ? ` (${settledText(interrupted)})` : ''
        lines.push(damaged ? `${damagedText(name, { last_good_revision: revision })}${settled}` : `“${name}” at revision ${revision}${settled}`)
        console.log(`[recovery] ${old.id} -> ${session.id} revision ${revision} file ${session.binding.source?.name ?? '-'} modified ${session.modified}`)
      } catch (error) {
        lines.push(`“${old.snapshot.name}” could not be recovered: ${String(error)}`)
        console.log(`[recovery] ${old.id} failed: ${String(error)}`)
      }
    }
    const health = await journalHealth().catch(() => null)
    const extra = health?.health ? healthText(health.health, nameOf) : null
    if (lines.length > 0) notify('info', `The image engine restarted. Recovered ${lines.join('; ')}. Undo history was not kept.${extra ? ` ${extra}` : ''}`)
    else if (extra) notify('info', extra)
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
  const reply = await journalHealth()
  const open = new Set(store.state.docs.map((d) => d.id))
  const journals = reply.journals.filter((j) => !open.has(j.journal_id))
  const text = reply.health ? healthText(reply.health, nameOf) : null
  if (journals.length > 0) store.set({ dialog: 'recover', journals, journalNote: text, keptFiles: reply.health?.kept_files ?? [] })
  if (text) notify('info', text, 'app')
  console.log(`[recovery] ${journals.length} journals offered; journal ${reply.health?.status ?? 'unknown'}`)
}

export async function recoverJournals(entries: readonly JournalEntry[]): Promise<void> {
  for (const entry of entries) {
    if (!entry.recoverable) continue
    try {
      const { session, revision } = await recoverOne(entry.journal_id, undefined, entry.damaged !== undefined)
      session.keepModified(true)
      setActiveDocument(session.id, (s) => ({ docs: [...s.docs, session] }), { modals: 'end' })
      fit(session)
      if (entry.damaged) notify('info', damagedText(entry.name, { last_good_revision: revision }), 'app')
    } catch (error) {
      notify('refusal', `Could not recover “${entry.name}”: ${String(error)}`, 'app')
    }
  }
  viewport.invalidate()
}

export async function discardJournals(entries: readonly JournalEntry[]): Promise<void> {
  for (const entry of entries) await call('journal.discard', { journal_id: entry.journal_id }).catch(() => undefined)
}

export async function showRecoveryFiles(fromRecover = false): Promise<void> {
  try {
    const reply = await journalHealth()
    store.set({ dialog: 'recoveryFiles', keptFiles: reply.health?.kept_files ?? [], keptFromRecover: fromRecover })
  } catch (error) {
    notify('refusal', `Could not list the recovery files: ${String(error)}`, 'app')
  }
}

export async function cleanUpRecoveryFiles(names: readonly string[]): Promise<void> {
  if (names.length === 0) return
  try {
    const reply = await call<JournalCleanup>('journal.cleanup', { files: names })
    const text = cleanupText(reply.result)
    store.set({ status: text })
    notify('info', text, 'app')
    console.log(`[recovery] cleanup removed ${reply.result.removed.length} refused ${reply.result.refused.length} failed ${reply.result.failed.length}`)
  } catch (error) {
    notify('refusal', `Could not remove the recovery files: ${String(error)}`, 'app')
  }
  const after = await journalHealth().catch(() => null)
  store.set({ keptFiles: after?.health?.kept_files ?? [], journalNote: after?.health ? healthText(after.health, nameOf) : null })
}

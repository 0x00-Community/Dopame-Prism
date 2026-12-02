import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { BlendMode } from '../../model/types.ts'
import type { HistorySourceRef } from '../../model/memory.ts'
import type { DocumentSession } from '../../session/session.ts'
import { guarded } from './internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { afterHistory, historyBlocked } from './sessions.ts'

export function undo(): void {
  const doc = store.doc
  if (doc && !historyBlocked()) void guarded(() => doc.undo()).then(afterHistory)
}

export function redo(): void {
  const doc = store.doc
  if (doc && !historyBlocked()) void guarded(() => doc.redo()).then(afterHistory)
}

export function stepHistory(target: number): void {
  const doc = store.doc
  if (!doc || historyBlocked()) return
  void guarded(async () => {
    while (doc.historyCursor > target) if (!(await doc.undo())) break
    while (doc.historyCursor < target) if (!(await doc.redo())) break
  }).then(afterHistory)
}

export function setHistorySource(doc: DocumentSession, source: HistorySourceRef): Promise<void> {
  return guarded(() => doc.setHistorySource(source)) as Promise<void>
}

let toggled: { readonly doc: string; readonly cursor: number } | null = null

export function toggleLastState(): void {
  const doc = store.doc
  if (!doc || historyBlocked()) return
  const back = toggled?.doc === doc.id && toggled.cursor === doc.historyCursor
  void guarded(async () => {
    if (back) await doc.redo()
    else await doc.undo()
    toggled = back ? null : { doc: doc.id, cursor: doc.historyCursor }
  }).then(afterHistory)
}

export function revert(): void {
  const doc = store.doc
  if (!doc || doc.historyCursor === 0 || historyBlocked()) return
  void guarded(async () => {
    while (doc.historyCursor > 0) if (!(await doc.undo())) break
  }).then(afterHistory)
}

export function fadeTarget(): { step: number; label: string; layer: string } | null {
  const doc = store.doc
  if (!doc || doc.historyCursor < 1) return null
  const entry = doc.history[doc.historyCursor - 1]!
  if (entry.label.startsWith('Fade ')) return null
  return { step: doc.historyCursor, label: entry.label || 'Edit', layer: doc.activeLayerId }
}

export function previewFade(target: { step: number; label: string; layer: string }, opacity: number, mode: BlendMode, first: boolean): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  return guarded(() =>
    doc.commitPreview(`Fade ${target.label}`, [op('history.fade', target.layer, { step: target.step, opacity: Math.round(opacity * 100) / 100, mode })], 'fade', { amend: !first }),
  ).then(() => viewport.invalidate())
}

export function cancelFade(): Promise<void> {
  const doc = store.doc
  return doc ? guarded(() => doc.dropPreview()) : Promise.resolve()
}

export function restoreSnapshot(index: number, name: string): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit(name, [op('history.snapshot.restore', '', { index })]))
}

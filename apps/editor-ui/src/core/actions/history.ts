import { store } from '../store.ts'
import { op } from '../ops.ts'
import type { BlendMode } from '../types.ts'
import { viewport, guarded } from './internal.ts'

export function undo(): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.undo())
}

export function redo(): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.redo())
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
  return guarded(() => doc.commit(`Fade ${target.label}`, [op('history.fade', target.layer, { step: target.step, opacity: Math.round(opacity * 100) / 100, mode })], { amend: !first })).then(() => viewport.invalidate())
}

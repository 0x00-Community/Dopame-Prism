import { store } from '../../state/store.ts'
import { op, type RemoveStroke } from '../../model/ops.ts'
import { guardLayer } from '../core/guard.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'

let live: { size: number; dabs: number[] } | null = null

function draftOf(): readonly RemoveStroke[] {
  return store.state.removeDraft?.strokes ?? []
}

function bump(strokes: readonly RemoveStroke[], isLive: boolean): void {
  store.set((s) => ({ removeDraft: { strokes, live: isLive, version: (s.removeDraft?.version ?? 0) + 1 } }))
  viewport.invalidate()
}

export function beginRemoveStroke(size: number): boolean {
  const doc = store.doc
  if (!doc) return false
  const layer = guardLayer(doc, {
    group: 'use the Remove tool',
    hidden: 'use the Remove tool',
    text: 'using the Remove tool',
    mask: 'The Remove tool works on layer pixels only.',
    locks: { verb: 'use the Remove tool', refuse: ['pixels'] },
  })
  if (!layer) return false
  live = { size, dabs: [] }
  bump([...draftOf(), live], true)
  return true
}

export function addRemoveDabs(dabs: readonly number[]): void {
  if (!live || dabs.length === 0) return
  live.dabs.push(...dabs)
  bump(draftOf(), true)
}

export function endRemoveStroke(): void {
  if (!live) return
  live = null
  const strokes = draftOf().filter((s) => s.dabs.length >= 2)
  if (strokes.length === 0) {
    cancelRemove()
    return
  }
  bump(strokes, false)
  if (store.state.remove.eachStroke) commitRemove()
  else store.set({ status: 'Brush over more, then press Enter (✓) to remove or Esc to cancel.' })
}

export function commitRemove(): void {
  const doc = store.doc
  const strokes = draftOf().filter((s) => s.dabs.length >= 2)
  if (!doc || strokes.length === 0 || live) return
  const args = { strokes, seed: Math.floor(Math.random() * 0x7fffffff), ...(store.state.remove.sampleAll ? { sample_all: true } : {}) }
  store.set({ status: 'Removing…' })
  void guarded(() => doc.commit('Remove Tool', [op('stroke.remove', doc.activeLayerId, args)])).then(() => {
    const rest = draftOf().filter((s) => !strokes.includes(s))
    store.set((s) => ({ removeDraft: rest.length && s.removeDraft ? { ...s.removeDraft, strokes: rest, version: s.removeDraft.version + 1 } : null, status: '' }))
    viewport.invalidate()
  })
}

export function cancelRemove(): void {
  live = null
  store.set({ removeDraft: null, status: '' })
  viewport.invalidate()
}

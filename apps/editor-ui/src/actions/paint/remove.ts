import { store, type AppState } from '../../state/store.ts'
import { op, type RemoveStroke } from '../../model/ops.ts'
import { guardLayer } from '../core/guard.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { patchDocUi } from '../../state/docUi.ts'
import type { ModalEdit } from '../core/modal.ts'
import { hint } from '../../state/notify.ts'

function draftOf(): readonly RemoveStroke[] {
  return store.state.removeDraft?.strokes ?? []
}

function bump(strokes: readonly RemoveStroke[], isLive: boolean): void {
  store.set((s) => ({ removeDraft: { strokes, live: isLive, version: (s.removeDraft?.version ?? 0) + 1 } }))
  viewport.invalidate()
}

function leftAfter(draft: AppState['removeDraft'], done: readonly RemoveStroke[]): AppState['removeDraft'] {
  const rest = (draft?.strokes ?? []).filter((s) => !done.includes(s))
  return rest.length && draft ? { ...draft, strokes: rest, version: draft.version + 1 } : null
}

class RemoveEdit implements ModalEdit {
  readonly id = 'remove'
  #live: { size: number; dabs: number[] } | null = null

  readonly active = (s: AppState): boolean => !!s.removeDraft && !s.removeDraft.live

  beginStroke(size: number): boolean {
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
    this.#live = { size, dabs: [] }
    bump([...draftOf(), this.#live], true)
    return true
  }

  addDabs(dabs: readonly number[]): void {
    if (!this.#live || dabs.length === 0) return
    this.#live.dabs.push(...dabs)
    bump(draftOf(), true)
  }

  endStroke(): void {
    if (!this.#live) return
    this.#live = null
    const strokes = draftOf().filter((s) => s.dabs.length >= 2)
    if (strokes.length === 0) {
      this.cancel()
      return
    }
    bump(strokes, false)
    if (store.state.remove.eachStroke) this.commit()
    else hint('Brush over more, then press Enter (✓) to remove or Esc to cancel.')
  }

  readonly commit = (): void => {
    const doc = store.doc
    const strokes = draftOf().filter((s) => s.dabs.length >= 2)
    if (!doc || strokes.length === 0 || this.#live) return
    const args = { strokes, seed: Math.floor(Math.random() * 0x7fffffff), ...(store.state.remove.sampleAll ? { sample_all: true } : {}) }
    hint('Removing…')
    void guarded(() => doc.commit('Remove Tool', [op('stroke.remove', doc.activeLayerId, args)])).then(() => {
      store.set((s) => ({ ...patchDocUi(s, doc.id, (ui) => ({ removeDraft: leftAfter(ui.removeDraft, strokes), docStatus: null })), ...(s.activeDoc === doc.id ? { status: '' } : {}) }))
      viewport.invalidate()
    })
  }

  readonly cancel = (): void => {
    this.#live = null
    store.set({ removeDraft: null, status: '' })
    viewport.invalidate()
  }
}

export const removeEdit = new RemoveEdit()

export function beginRemoveStroke(size: number): boolean {
  return removeEdit.beginStroke(size)
}

export function addRemoveDabs(dabs: readonly number[]): void {
  removeEdit.addDabs(dabs)
}

export function endRemoveStroke(): void {
  removeEdit.endStroke()
}

export function commitRemove(): void {
  removeEdit.commit()
}

export function cancelRemove(): void {
  removeEdit.cancel()
}

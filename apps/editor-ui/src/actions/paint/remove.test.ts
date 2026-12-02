import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { setViewport, viewportPort } from '../../platform/viewport.ts'
import { activeModal } from '../core/modal.ts'
import { removeEdit } from './remove.ts'

interface FakeDoc {
  readonly session: DocumentSession
  readonly commits: { label: string; ops: EditOp[] }[]
}

function fakeDoc(kind = 'pixel'): FakeDoc {
  const commits: { label: string; ops: EditOp[] }[] = []
  const layer = { id: 'L1', name: 'Layer 1', kind, visible: true, parent_id: null }
  const session = {
    id: 'remove-doc',
    activeLayer: layer,
    activeLayerId: 'L1',
    layers: [layer],
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    commit: async (label: string, ops: EditOp[]) => {
      commits.push({ label, ops })
    },
  } as unknown as DocumentSession
  return { session, commits }
}

function open(doc: FakeDoc, eachStroke: boolean): void {
  store.set((s) => ({ docs: [doc.session] as AppState['docs'], activeDoc: doc.session.id, removeDraft: null, status: '', notice: null, remove: { ...s.remove, eachStroke } }))
}

const settle = () => new Promise((resolve) => setTimeout(resolve, 0))

describe('Remove tool as a modal edit', () => {
  test('a live stroke is not modal; ending it leaves a draft that Enter and Esc own', () => {
    const saved = viewportPort()
    let redraws = 0
    setViewport({ width: 10, height: 10, dpr: 1, invalidate: () => redraws++ })
    open(fakeDoc(), false)
    assert.equal(removeEdit.beginStroke(20), true)
    removeEdit.addDabs([1, 1, 2, 2])
    assert.equal(store.state.removeDraft?.live, true)
    assert.equal(activeModal(), null)
    removeEdit.endStroke()
    assert.equal(store.state.removeDraft?.live, false)
    assert.equal(activeModal(), removeEdit)
    assert.equal(store.state.status, 'Brush over more, then press Enter (✓) to remove or Esc to cancel.')
    assert.equal(redraws, 3)
    removeEdit.cancel()
    assert.equal(store.state.removeDraft, null)
    setViewport(saved)
  })

  test('a stroke with fewer than two dabs is dropped and cancels the draft', () => {
    open(fakeDoc(), false)
    removeEdit.beginStroke(20)
    removeEdit.addDabs([5])
    removeEdit.endStroke()
    assert.equal(store.state.removeDraft, null)
  })

  test('with Remove after each stroke the stroke is committed as one stroke.remove', async () => {
    const doc = fakeDoc()
    open(doc, true)
    removeEdit.beginStroke(12)
    removeEdit.addDabs([1, 1, 3, 3])
    removeEdit.endStroke()
    await settle()
    assert.equal(doc.commits.length, 1)
    assert.equal(doc.commits[0]!.label, 'Remove Tool')
    assert.equal(doc.commits[0]!.ops[0]!.op, 'stroke.remove')
    assert.equal(store.state.removeDraft, null)
    assert.equal(store.state.status, '')
  })

  test('commit waits while a stroke is live, and type layers are refused', () => {
    const doc = fakeDoc()
    open(doc, false)
    removeEdit.beginStroke(12)
    removeEdit.addDabs([1, 1, 3, 3])
    removeEdit.commit()
    assert.equal(doc.commits.length, 0)
    removeEdit.cancel()
    open(fakeDoc('text'), false)
    assert.equal(removeEdit.beginStroke(12), false)
    assert.equal(store.state.status, 'This type layer must be rasterized before using the Remove tool (Layer > Rasterize Type).')
    store.set((s) => ({ docs: [], activeDoc: null, status: '', notice: null, remove: { ...s.remove, eachStroke: true } }))
  })
})

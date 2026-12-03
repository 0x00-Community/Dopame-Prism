import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { store, type AppState } from '../../state/store.ts'
import { activeModal, anyModalEdit, keyModal, sessionModal } from './modal.ts'

function state(patch: Record<string, unknown>): AppState {
  return { ...store.state, ...patch } as AppState
}

const box = { x: 0, y: 0, w: 10, h: 10 }
const quad = [
  [0, 0],
  [1, 0],
  [1, 1],
  [0, 1],
]

describe('modal edits', () => {
  test('nothing is active on a fresh store', () => {
    assert.equal(activeModal(state({})), null)
    assert.equal(keyModal(state({})), null)
    assert.equal(sessionModal(state({})), null)
  })

  test('a batch sees drafts on the front document and parked on other documents', () => {
    assert.equal(anyModalEdit(state({ docUi: {} })), false)
    assert.equal(anyModalEdit(state({ docUi: {}, transform: {} })), true)
    assert.equal(anyModalEdit(state({ docUi: {}, crop: box })), true)
    assert.equal(anyModalEdit(state({ docUi: { b: { warp: {} } } })), true)
    assert.equal(anyModalEdit(state({ docUi: { b: { activePath: 'p' } } })), false)
  })

  test('one priority order decides between open drafts', () => {
    const both = state({ transform: {}, fieldBlur: {} })
    assert.equal(activeModal(both)?.id, 'fieldBlur')
    assert.equal(keyModal(both)?.id, 'fieldBlur')
    assert.equal(sessionModal(both)?.id, 'fieldBlur')
    const warpAndText = state({ warp: {}, textEdit: {} })
    assert.equal(sessionModal(warpAndText)?.id, 'warp')
  })

  test('a live Remove stroke is not a modal edit yet', () => {
    assert.equal(activeModal(state({ removeDraft: { strokes: [], live: true, version: 1 } })), null)
    assert.equal(activeModal(state({ removeDraft: { strokes: [], live: false, version: 1 } }))?.id, 'remove')
  })

  test('crop and perspective crop take Enter and Esc only with their tool, and undo leaves them alone', () => {
    assert.equal(keyModal(state({ crop: box, tool: 'crop' }))?.id, 'crop')
    assert.equal(keyModal(state({ crop: box, tool: 'move' })), null)
    assert.equal(keyModal(state({ perspCrop: quad, crop: box, tool: 'crop' }))?.id, 'crop')
    assert.equal(keyModal(state({ perspCrop: quad, tool: 'perspectiveCrop' }))?.id, 'perspCrop')
    assert.equal(sessionModal(state({ crop: box, tool: 'crop' })), null)
    assert.equal(sessionModal(state({ crop: box, tool: 'crop', transform: {} }))?.id, 'transform')
  })

  test('text editing, selection drafts and the pen keep their own keys but end with the session', () => {
    for (const patch of [{ textEdit: {} }, { draft: {} }, { penSubpath: 0 }]) {
      assert.equal(keyModal(state(patch)), null)
      assert.notEqual(sessionModal(state(patch)), null)
    }
    assert.equal(keyModal(state({ textEdit: {}, transform: {} }))?.id, 'transform')
  })
})

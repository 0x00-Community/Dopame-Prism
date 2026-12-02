import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { store } from '../../state/store.ts'
import { onDocumentSwitch, setActiveDocument } from './activeDocument.ts'

describe('setActiveDocument', () => {
  test('ends the modal edits only when the active document changes', () => {
    let ended = 0
    onDocumentSwitch(() => {
      ended++
      assert.equal(store.state.activeDoc, 'a')
    })
    store.set({ activeDoc: 'a' })
    setActiveDocument('a')
    assert.equal(ended, 0)
    setActiveDocument('b', () => ({ status: 'switched' }))
    assert.equal(ended, 1)
    assert.equal(store.state.activeDoc, 'b')
    assert.equal(store.state.status, 'switched')
    store.set({ activeDoc: 'a' })
    setActiveDocument('c', () => ({}), { keepModals: true })
    assert.equal(ended, 1)
    assert.equal(store.state.activeDoc, 'c')
    store.set({ activeDoc: null, status: '' })
  })
})

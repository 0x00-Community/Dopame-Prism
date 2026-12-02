import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { store } from '../../state/store.ts'
import { onDocumentSwitch, setActiveDocument } from './activeDocument.ts'
import { endAllModals } from './modal.ts'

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
  test('the registered modal registry cancels open drafts and clears the crop boxes on a switch', () => {
    onDocumentSwitch(endAllModals)
    const tool = store.state.tool
    const caFill = { sampling: 'auto', output: 'current', brush: 40, seed: 1, version: 0 } as const
    const fieldBlur = { pins: [{ x: 1, y: 1, blur: 15 }], selected: 0 }
    store.set({ activeDoc: 'a', caFill, fieldBlur, crop: { x: 0, y: 0, w: 4, h: 4 }, tool: 'crop' })
    setActiveDocument('a')
    assert.equal(store.state.caFill, caFill)
    setActiveDocument('b')
    assert.equal(store.state.caFill, null)
    assert.equal(store.state.fieldBlur, null)
    assert.equal(store.state.crop, null)
    assert.equal(store.state.activeDoc, 'b')
    store.set({ activeDoc: null, tool })
  })
})

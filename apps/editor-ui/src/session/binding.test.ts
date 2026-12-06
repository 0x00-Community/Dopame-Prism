import { test } from 'node:test'
import assert from 'node:assert/strict'
import { DocumentBinding, recoveredModified } from './binding.ts'

test('a fresh binding has no file, no save target and no smart link', () => {
  const b = new DocumentBinding()
  assert.equal(b.source, null)
  assert.equal(b.saving.original, null)
  assert.equal(b.saving.savedTo, null)
  assert.equal(b.smartLink, null)
})

test('a smart link names its parent by binding, which a recovered parent keeps', () => {
  const parent = new DocumentBinding()
  const child = new DocumentBinding()
  child.smartLink = { parent, layer: 'L3' }
  const docs = [{ id: 'recovered-id', binding: parent }]
  assert.equal(docs.find((d) => d.binding === child.smartLink?.parent)?.id, 'recovered-id')
})

test('a recovered document is modified when it was, or when the worker restored another revision than the page knew', () => {
  assert.equal(recoveredModified(false, 5, 5), false)
  assert.equal(recoveredModified(true, 5, 5), true)
  assert.equal(recoveredModified(false, 5, 6), true)
  assert.equal(recoveredModified(false, 6, 5), true)
})

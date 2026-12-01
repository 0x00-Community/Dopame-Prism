import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { wheelIsZoom } from './dialogNav.ts'

describe('wheel on the canvas', () => {
  test('the wheel zooms or pans as the preference says', () => {
    const plain = { ctrlKey: false, metaKey: false, altKey: false }
    assert.equal(wheelIsZoom(plain, false), false)
    assert.equal(wheelIsZoom({ ...plain, metaKey: true }, false), true)
    assert.equal(wheelIsZoom(plain, true), true)
    assert.equal(wheelIsZoom({ ...plain, altKey: true }, true), false)
  })
})

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { navGesture, wheelIsZoom } from './dialogNav.ts'

const press = (button: number, mods: Partial<{ metaKey: boolean; ctrlKey: boolean; altKey: boolean }> = {}) => ({ button, metaKey: false, ctrlKey: false, altKey: false, ...mods })

describe('canvas navigation under a dialog', () => {
  test('only Space and the middle button navigate; a plain click does nothing', () => {
    assert.equal(navGesture(press(0), false), null)
    assert.equal(navGesture(press(0, { altKey: true }), false), null)
    assert.equal(navGesture(press(2), true), null)
    assert.equal(navGesture(press(1), false), 'pan')
    assert.equal(navGesture(press(0), true), 'pan')
  })

  test('Command-Space zooms in, Option-Space and Command-Option-Space zoom out', () => {
    assert.equal(navGesture(press(0, { metaKey: true }), true), 'zoomIn')
    assert.equal(navGesture(press(0, { ctrlKey: true }), true), 'zoomIn')
    assert.equal(navGesture(press(0, { altKey: true }), true), 'zoomOut')
    assert.equal(navGesture(press(0, { metaKey: true, altKey: true }), true), 'zoomOut')
  })

  test('the wheel zooms or pans as the preference says', () => {
    const plain = { ctrlKey: false, metaKey: false, altKey: false }
    assert.equal(wheelIsZoom(plain, false), false)
    assert.equal(wheelIsZoom({ ...plain, metaKey: true }, false), true)
    assert.equal(wheelIsZoom(plain, true), true)
    assert.equal(wheelIsZoom({ ...plain, altKey: true }, true), false)
  })
})

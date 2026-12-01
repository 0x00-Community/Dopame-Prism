import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { NOTHING_DRAWN, rulerKeys, rulerStale } from './rulerRedraw.ts'

const view = { zoom: 0.55, panX: 120, panY: 80 }

describe('ruler redraw', () => {
  test('a canvas is drawn the first time it is seen', () => {
    const canvas = {}
    assert.equal(rulerStale(NOTHING_DRAWN, canvas, rulerKeys(1000, 700, view, 2, null, 'dark').top), true)
  })

  test('the same canvas with the same view is not drawn again', () => {
    const canvas = {}
    const key = rulerKeys(1000, 700, view, 2, null, 'dark').top
    assert.equal(rulerStale({ canvas, key }, canvas, key), false)
  })

  test('a new canvas is drawn even when the view is unchanged', () => {
    const key = rulerKeys(1000, 700, view, 2, null, 'dark').left
    assert.equal(rulerStale({ canvas: {}, key }, {}, key), true)
  })

  test('no canvas means nothing to draw', () => {
    assert.equal(rulerStale(NOTHING_DRAWN, null, 'x'), false)
    assert.equal(rulerStale({ canvas: {}, key: 'x' }, null, 'y'), false)
  })

  test('size, zoom, pan, dpr, flip and theme each force a redraw of the ruler they affect', () => {
    const canvas = {}
    const base = rulerKeys(1000, 700, view, 2, null, 'dark')
    const stale = (k: { top: string; left: string }) => [
      rulerStale({ canvas, key: base.top }, canvas, k.top),
      rulerStale({ canvas, key: base.left }, canvas, k.left),
    ]
    assert.deepEqual(stale(rulerKeys(1001, 700, view, 2, null, 'dark')), [true, false])
    assert.deepEqual(stale(rulerKeys(1000, 701, view, 2, null, 'dark')), [false, true])
    assert.deepEqual(stale(rulerKeys(1000, 700, { ...view, zoom: 1 }, 2, null, 'dark')), [true, true])
    assert.deepEqual(stale(rulerKeys(1000, 700, { ...view, panX: 0 }, 2, null, 'dark')), [true, false])
    assert.deepEqual(stale(rulerKeys(1000, 700, { ...view, panY: 0 }, 2, null, 'dark')), [false, true])
    assert.deepEqual(stale(rulerKeys(1000, 700, view, 1, null, 'dark')), [true, true])
    assert.deepEqual(stale(rulerKeys(1000, 700, view, 2, 1000, 'dark')), [true, false])
    assert.deepEqual(stale(rulerKeys(1000, 700, view, 2, null, 'light')), [true, true])
    assert.deepEqual(stale(rulerKeys(1000, 700, view, 2, null, 'dark')), [false, false])
  })
})

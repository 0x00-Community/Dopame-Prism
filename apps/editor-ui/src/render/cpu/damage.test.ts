import { test } from 'node:test'
import assert from 'node:assert/strict'
import { boxMinus, boxOf, boxesArea, centres, intersectBox, mergeBoxes } from './damage.ts'

test('boxOf pads, rounds out and clamps to the canvas', () => {
  assert.deepEqual(boxOf([[10.5, 20.2], [30.1, 25]], 2, 100, 26), { x0: 8, y0: 18, x1: 33, y1: 26 })
  assert.equal(boxOf([[-50, -50], [-10, -10]], 2, 100, 100), null)
})

test('mergeBoxes joins overlapping and touching boxes and keeps apart ones', () => {
  const a = { x0: 0, y0: 0, x1: 10, y1: 10 }
  const b = { x0: 5, y0: 5, x1: 20, y1: 20 }
  const c = { x0: 100, y0: 100, x1: 110, y1: 110 }
  assert.deepEqual(mergeBoxes([a, b, c], 8), [{ x0: 0, y0: 0, x1: 20, y1: 20 }, c])
  assert.deepEqual(mergeBoxes([a, c], 1), [{ x0: 0, y0: 0, x1: 110, y1: 110 }])
  assert.equal(boxesArea([a, c]), 200)
})

test('boxMinus leaves up to four strips around the inner box', () => {
  const outer = { x0: 0, y0: 0, x1: 100, y1: 50 }
  assert.deepEqual(boxMinus(outer, { x0: 10, y0: 5, x1: 90, y1: 50 }), [
    { x0: 0, y0: 0, x1: 100, y1: 5 },
    { x0: 0, y0: 5, x1: 10, y1: 50 },
    { x0: 90, y0: 5, x1: 100, y1: 50 },
  ])
  assert.deepEqual(boxMinus(outer, null), [outer])
  assert.deepEqual(boxMinus(outer, { x0: 200, y0: 0, x1: 300, y1: 50 }), [outer])
  assert.deepEqual(boxMinus(outer, { x0: -1, y0: -1, x1: 101, y1: 51 }), [])
  assert.equal(boxesArea(boxMinus(outer, { x0: 30, y0: 10, x1: 60, y1: 20 })) + 30 * 10, 100 * 50)
  assert.deepEqual(intersectBox(outer, { x0: 50, y0: 50, x1: 60, y1: 60 }), null)
})

test('centres gives the device pixels whose centres fall in a span, as the GPU display tests them', () => {
  assert.deepEqual(centres(10, 20.4), [10, 20])
  assert.deepEqual(centres(10, 20.6), [10, 21])
  assert.deepEqual(centres(-3.2, 7.5), [-3, 7])
})

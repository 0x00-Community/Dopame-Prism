import { test } from 'node:test'
import assert from 'node:assert/strict'
import { boxOf, boxesArea, mergeBoxes } from './damage.ts'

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

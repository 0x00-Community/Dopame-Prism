import { test } from 'node:test'
import assert from 'node:assert/strict'
import { displayLevel, MAX_LEVEL, TILE } from './display.ts'

test('display level picks the coarsest pyramid level that still has a pixel per screen pixel', () => {
  assert.equal(displayLevel(1, 1), 0)
  assert.equal(displayLevel(0.5, 1), 1)
  assert.equal(displayLevel(0.5, 2), 0)
  assert.equal(displayLevel(0.3, 1), 1)
  assert.equal(displayLevel(0.25, 1), 2)
  assert.equal(displayLevel(4, 2), 0)
})

test('display level is clamped to the pyramid depth', () => {
  assert.equal(displayLevel(0.001, 1), MAX_LEVEL)
  assert.equal(displayLevel(0.001, 1, 2), 2)
  assert.equal(MAX_LEVEL, 4)
  assert.equal(TILE, 256)
})

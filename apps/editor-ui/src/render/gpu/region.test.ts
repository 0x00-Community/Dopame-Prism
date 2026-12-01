import assert from 'node:assert/strict'
import { test } from 'node:test'
import { nextRegion } from './region.ts'

test('a region is the visible rect plus a quarter and 64 texels on each side, clamped to the level', () => {
  assert.deepEqual(nextRegion(0, 3840, 2160, 1000, 500, 1400, 700, null), { level: 0, x: 836, y: 386, w: 728, h: 428 })
  assert.deepEqual(nextRegion(1, 1920, 1080, 0, 0, 1920, 1080, null), { level: 1, x: 0, y: 0, w: 1920, h: 1080 })
})

test('the region is kept while the visible rect stays inside it at the same level', () => {
  const r = nextRegion(0, 3840, 2160, 1000, 500, 1400, 700, null)
  assert.equal(nextRegion(0, 3840, 2160, 1050, 520, 1450, 720, r), null)
  assert.notEqual(nextRegion(0, 3840, 2160, 1400, 500, 1800, 700, r), null)
  assert.notEqual(nextRegion(1, 1920, 1080, 500, 250, 700, 350, r), null)
})

test('zooming in replaces a region more than three times the area it needs', () => {
  const whole = nextRegion(0, 3840, 2160, 0, 0, 3840, 2160, null)
  assert.deepEqual(whole, { level: 0, x: 0, y: 0, w: 3840, h: 2160 })
  assert.deepEqual(nextRegion(0, 3840, 2160, 1667, 920, 2173, 1240, whole), { level: 0, x: 1476, y: 776, w: 888, h: 608 })
  assert.equal(nextRegion(0, 3840, 2160, 400, 200, 3440, 1960, whole), null)
})

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { diffStats } from './readback.ts'

describe('diffStats', () => {
  const rect = { x: 10, y: 20, w: 4, h: 3 }
  const base = () => new Uint8Array(rect.w * rect.h * 4).fill(100)

  test('equal images have no differing pixels and no box', () => {
    assert.deepEqual(diffStats(base(), base(), rect, 1), { max: 0, count: 0, box: null })
  })

  test('reports the largest channel difference, the pixel count and the bounding box in rect coordinates', () => {
    const a = base()
    const b = base()
    b[(1 * rect.w + 1) * 4 + 2] = 103
    b[(2 * rect.w + 3) * 4 + 3] = 99
    assert.deepEqual(diffStats(a, b, rect, 1), { max: 3, count: 2, box: { x: 11, y: 21, w: 3, h: 2 } })
  })

  test('scales float channels to 8-bit steps', () => {
    const a = new Float32Array(rect.w * rect.h * 4)
    const b = new Float32Array(rect.w * rect.h * 4)
    b[0] = 2 / 255
    assert.equal(diffStats(a, b, rect, 255).max, 2)
  })
})

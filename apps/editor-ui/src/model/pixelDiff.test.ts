import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { pixelDiff } from './pixelDiff.ts'

describe('pixelDiff', () => {
  const width = 4
  const height = 3
  const base = () => new Uint8Array(width * height * 4).fill(100)

  test('equal images report nothing', () => {
    assert.deepEqual(pixelDiff(base(), base(), { width, height }), { max: 0, maxAt: -1, sum: 0, samples: 48, over: 0, pixels: 0, box: null })
  })

  test('largest channel difference, its first pixel, the count over the threshold and the box', () => {
    const a = base()
    const b = base()
    b[(1 * width + 1) * 4 + 2] = 103
    b[(2 * width + 3) * 4 + 3] = 97
    b[(2 * width + 0) * 4 + 0] = 101
    const d = pixelDiff(a, b, { width, height })
    assert.equal(d.max, 3)
    assert.equal(d.maxAt, 1 * width + 1)
    assert.equal(d.sum, 7)
    assert.equal(d.over, 2)
    assert.equal(d.pixels, 3)
    assert.deepEqual(d.box, { x: 0, y: 1, w: 4, h: 2 })
  })

  test('different strides, a column range and a scale', () => {
    const rgba = new Uint8Array(width * height * 4).fill(10)
    const rgb = new Uint8Array(width * height * 3).fill(10)
    rgb[(0 * width + 3) * 3 + 1] = 14
    rgb[(0 * width + 0) * 3 + 1] = 30
    const right = pixelDiff(rgba, rgb, { width, height, channels: 3, strideA: 4, strideB: 3, x0: 2, x1: 4, threshold: 3 })
    assert.deepEqual([right.max, right.samples, right.over, right.pixels], [4, 2 * height * 3, 1, 1])
    const scaled = pixelDiff(new Float32Array([0, 0, 0, 0]), new Float32Array([2 / 255, 0, 0, 0]), { width: 1, height: 1, scale: 255 })
    assert.equal(Math.round(scaled.max * 1000) / 1000, 2)
  })
})

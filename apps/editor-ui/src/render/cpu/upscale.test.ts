import { test } from 'node:test'
import assert from 'node:assert/strict'
import { extend, upscale } from './upscale.ts'

test('upscale repeats every pixel k times in both directions', () => {
  const src = new Uint8ClampedArray([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24])
  const out = upscale(src, 3, 2, 2)
  assert.equal(out.length, 6 * 4 * 4)
  for (let y = 0; y < 4; y++) {
    for (let x = 0; x < 6; x++) {
      const s = (Math.floor(y / 2) * 3 + Math.floor(x / 2)) * 4
      assert.deepEqual([...out.subarray((y * 6 + x) * 4, (y * 6 + x) * 4 + 4)], [...src.subarray(s, s + 4)])
    }
  }
})

test('upscale by one copies the pixels', () => {
  const src = new Uint8ClampedArray([9, 8, 7, 6, 5, 4, 3, 2])
  assert.deepEqual([...upscale(src, 2, 1, 1)], [...src])
})

test('upscale of a sub-rectangle reads only that rectangle', () => {
  const src = new Uint8ClampedArray(4 * 3 * 4)
  for (let i = 0; i < 12; i++) src[i * 4] = i
  const out = upscale(src, 4, 3, 3, 1, 1, 2, 2)
  assert.equal(out.length, 6 * 6 * 4)
  for (let y = 0; y < 6; y++) {
    for (let x = 0; x < 6; x++) assert.equal(out[(y * 6 + x) * 4], (1 + Math.floor(y / 3)) * 4 + 1 + Math.floor(x / 3))
  }
})

test('extend crops to the content size and repeats its last column and row into the padding', () => {
  const src = new Uint8ClampedArray(3 * 2 * 4)
  for (let i = 0; i < 6; i++) src[i * 4] = i + 1
  const out = extend(src, 3, 2, 2, 2, 4, 3)
  const red = [...Array(12).keys()].map((i) => out[i * 4])
  assert.deepEqual(red, [1, 2, 2, 2, 4, 5, 5, 5, 4, 5, 5, 5])
  assert.equal(extend(src, 3, 2, 0, 2, 2, 2).every((v) => v === 0), true)
})

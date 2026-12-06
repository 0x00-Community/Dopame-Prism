import { test } from 'node:test'
import assert from 'node:assert/strict'
import { maskClipPixels } from './clipPixels.ts'

test('an 8-bit clip scales alpha by the selection and reports whether anything is left', () => {
  const bytes = new Uint8Array([10, 20, 30, 200, 1, 2, 3, 255])
  assert.equal(maskClipPixels({ depth: 8, bytes }, new Uint8Array([128, 0]), 2), true)
  assert.deepEqual([...bytes], [10, 20, 30, 100, 1, 2, 3, 0])
  assert.equal(maskClipPixels({ depth: 8, bytes: new Uint8Array([9, 9, 9, 9]) }, new Uint8Array([0]), 1), false)
})

test('a 16-bit clip scales the 16-bit alpha across both planes and keeps the colour planes', () => {
  const hi = [0x40, 0x80, 0xc0, 0x80, 0x12, 0x34, 0x56, 0x00]
  const lo = [0x11, 0x22, 0x33, 0xb9, 0x78, 0x9a, 0xbc, 0xc8]
  const bytes = new Uint8Array([...hi, ...lo])
  assert.equal(maskClipPixels({ depth: 16, bytes }, new Uint8Array([255, 128]), 2), true)
  const alpha = (i: number) => bytes[i * 4 + 3]! * 256 + bytes[8 + i * 4 + 3]!
  assert.equal(alpha(0), 0x80b9)
  assert.equal(alpha(1), Math.round((0x00c8 * 128) / 255))
  assert.deepEqual([...bytes.subarray(0, 3)], [0x40, 0x80, 0xc0])
  assert.deepEqual([...bytes.subarray(8, 11)], [0x11, 0x22, 0x33])
})

test('a 16-bit clip whose only alpha is in the low byte still counts as non-empty', () => {
  const bytes = new Uint8Array([0, 0, 0, 0, 0, 0, 0, 7])
  assert.equal(maskClipPixels({ depth: 16, bytes }, null, 1), true)
})

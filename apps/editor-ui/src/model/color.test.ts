import { test } from 'node:test'
import assert from 'node:assert/strict'
import { parseHex, rgbToHex } from './color.ts'

test('rgbToHex formats two lower-case digits per channel', () => {
  assert.equal(rgbToHex([0, 128, 255]), '#0080ff')
  assert.equal(rgbToHex([12.4, 0.6, 254.5].map(Math.round)), '#0c01ff')
  assert.deepEqual(parseHex(rgbToHex([1, 2, 3])), [1, 2, 3])
})

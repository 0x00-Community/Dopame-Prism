import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { guessRawLayout, initialRawLayout, isRawName, rawBytes, rawProblem, rawWire, type RawLayout } from './rawLayout.ts'

const GRAY: RawLayout = { width: 0, height: 0, channels: 1, depth: 8, interleaved: true, byteOrder: 'mac', header: 0 }

describe('Photoshop Raw layout', () => {
  test('isRawName matches only the .raw extension', () => {
    assert.ok(isRawName('scan.RAW'))
    assert.ok(!isRawName('raw.png'))
    assert.ok(!isRawName('photo.cr2'))
  })

  test('rawBytes counts the header and every channel sample', () => {
    assert.equal(rawBytes({ ...GRAY, width: 10, height: 4, channels: 3, depth: 16, header: 7 }), 247)
  })

  test('rawProblem explains layouts the file cannot hold', () => {
    const l = { ...GRAY, width: 10, height: 10, channels: 3 }
    assert.equal(rawProblem(300, l), null)
    assert.equal(rawProblem(299, l), 'This layout needs 300 bytes, but the file has 299.')
    assert.match(rawProblem(1e9, { ...l, width: 20000 }) ?? '', /1 to 16384/)
    assert.match(rawProblem(1e9, { ...l, channels: 57 }) ?? '', /1 to 56/)
    assert.match(rawProblem(1e9, { ...l, width: 2.5 }) ?? '', /whole numbers/)
    assert.match(rawProblem(1e9, { ...l, header: -1 }) ?? '', /negative/)
  })

  test('Guess finds the header when the size is known', () => {
    assert.deepEqual(guessRawLayout(1000, { ...GRAY, width: 30, height: 30 }), { ...GRAY, width: 30, height: 30, header: 100 })
  })

  test('Guess picks the most square size that fills the file', () => {
    assert.deepEqual(guessRawLayout(60000, { ...GRAY, channels: 3 }), { ...GRAY, channels: 3, width: 160, height: 125 })
    assert.deepEqual(guessRawLayout(1034, { ...GRAY, depth: 16, header: 10 }), { ...GRAY, depth: 16, header: 10, width: 32, height: 16 })
    assert.equal(guessRawLayout(1001, { ...GRAY, depth: 16 }), null)
    assert.equal(guessRawLayout(17, { ...GRAY, width: 30, height: 30, channels: 3 }), null)
  })

  test('the first layout assumes a square grayscale or RGB image', () => {
    assert.deepEqual(initialRawLayout(512 * 512), { ...GRAY, width: 512, height: 512 })
    assert.deepEqual(initialRawLayout(3 * 256 * 256), { ...GRAY, channels: 3, width: 256, height: 256 })
    assert.deepEqual(initialRawLayout(6), { ...GRAY, width: 3, height: 2 })
  })

  test('rawWire spells the byte order the way the worker reads it', () => {
    assert.deepEqual(rawWire({ ...GRAY, width: 2, height: 3, byteOrder: 'ibm', depth: 16, interleaved: false, header: 4 }), {
      width: 2,
      height: 3,
      channels: 1,
      depth: 16,
      interleaved: false,
      byte_order: 'ibm',
      header: 4,
    })
  })
})

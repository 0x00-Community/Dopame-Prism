import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { pageDistance, pickNext, UploadMeter } from './pageQueue.ts'

describe('pickNext', () => {
  test('the page nearest the view centre goes first', () => {
    const queue = [
      { level: 0, tx: 0, ty: 0 },
      { level: 0, tx: 5, ty: 5 },
      { level: 0, tx: 3, ty: 3 },
    ]
    assert.equal(pickNext(queue, { x: 3.5 * 256, y: 3.5 * 256, level: 0 }, 256), 2)
    assert.equal(pickNext(queue, { x: 6 * 256, y: 6 * 256, level: 0 }, 256), 1)
  })

  test('coarser fallback pages go before pages of the shown level', () => {
    const queue = [
      { level: 1, tx: 2, ty: 2 },
      { level: 4, tx: 0, ty: 0 },
    ]
    assert.equal(pickNext(queue, { x: 1280, y: 1280, level: 1 }, 256), 1)
  })

  test('distances are measured in level-0 pixels', () => {
    assert.equal(pageDistance({ level: 2, tx: 0, ty: 0 }, { x: 512, y: 512, level: 2 }, 256), 0)
    assert.equal(pageDistance({ level: 0, tx: 1, ty: 0 }, { x: 128, y: 128, level: 0 }, 256), 256)
  })

  test('first in, first out without a focus; -1 when empty', () => {
    assert.equal(pickNext([{ level: 0, tx: 9, ty: 9 }, { level: 0, tx: 0, ty: 0 }], null, 256), 0)
    assert.equal(pickNext([], { x: 0, y: 0, level: 0 }, 256), -1)
  })
})

describe('UploadMeter', () => {
  test('caps the bytes per frame but always admits the first upload', () => {
    const meter = new UploadMeter(1000)
    assert.equal(meter.admit(600, 1), true)
    assert.equal(meter.admit(300, 1), true)
    assert.equal(meter.admit(300, 1), false)
    assert.equal(meter.admit(5000, 2), true)
    assert.equal(meter.admit(1, 2), false)
    assert.equal(meter.admit(1, 3), true)
  })
})

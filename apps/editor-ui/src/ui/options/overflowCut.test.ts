import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { overflowCut } from './overflowCut.ts'

const row = (...widths: number[]) => {
  let x = 8
  return widths.map((w) => {
    const e = { left: x, right: x + w }
    x += w + 10
    return e
  })
}

describe('options bar overflow', () => {
  test('nothing is cut when the row fits', () => {
    assert.equal(overflowCut(row(100, 100, 100), 400, 400, 24), null)
    assert.equal(overflowCut(row(100, 100, 100), 400, 401, 24), null)
  })

  test('the first control that reaches under the » button and everything after it move to the menu', () => {
    const r = row(100, 100, 100, 100)
    assert.equal(overflowCut(r, 340, 448, 24), 2)
    assert.equal(overflowCut(r, 360, 448, 24), 3)
    assert.equal(overflowCut(r, 50, 448, 24), 0)
  })
})

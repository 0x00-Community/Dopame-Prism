import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { shapeOutline, triangleOutline } from './shapeOutline.ts'

const REFS: ReadonlyArray<readonly [number, number, number, readonly [number, number, number, number]]> = [
  [12, 0, 42, [49.82402, 36.281567, 93.817222, 96.1692]],
  [12, 3, 54, [47.280025, 34.691571, 95.271528, 99.093926]],
  [0, 2, 6, [60, 16.226408, 102, 6.391505]],
  [100, 0, 90, [36.499947, 57.600085, 85.721709, 81.923145]],
]

describe('triangle outline', () => {
  test('matches the reference points the C++ test checks', () => {
    for (const [r, d, n, want] of REFS) {
      const p = triangleOutline(10, 20, 100, 80, r, d)
      assert.equal(p.length, n)
      const h = p.length / 2
      const got = [p[0]!, p[1]!, p[h]!, p[h + 1]!]
      for (let i = 0; i < 4; i++) assert.ok(Math.abs(got[i]! - want[i]!) < 1e-5, `r ${r} d ${d} i ${i}`)
    }
  })

  test('a sharp triangle has its apex at the top centre and its base on the box bottom', () => {
    assert.deepEqual(shapeOutline({ kind: 'triangle', x: 0, y: 0, w: 40, h: 30 })?.map((v) => Math.round(v * 1e6) / 1e6), [20, 0, 40, 30, 0, 30])
  })

  test('a radius past the inradius gives the incircle', () => {
    const p = triangleOutline(0, 0, 60, 60, 1e4)
    const side = Math.hypot(30, 60)
    const per = 60 + 2 * side
    const ix = (60 * 30 + side * 60) / per
    const iy = (2 * side * 60) / per
    for (let i = 0; i < p.length; i += 2) assert.ok(Math.abs(Math.hypot(p[i]! - ix, p[i + 1]! - iy) - (60 * 60) / per) < 1e-9)
  })
})

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { curvatureAnchors, flatten, type CurvePoint } from './paths.ts'

describe('curvature pen anchors', () => {
  test('two points make a straight segment with corner ends', () => {
    assert.deepEqual(curvatureAnchors([[0, 0, false], [30, 0, false]], false), [
      [0, 0, 0, 0, 0, 0],
      [30, 0, 30, 0, 30, 0],
    ])
  })

  test('a middle point gets handles along the chord of its neighbours, a third of each segment long', () => {
    const [, mid] = curvatureAnchors([[0, 0, false], [30, 40, false], [60, 0, false]], false)
    assert.deepEqual(mid, [30, 40, 30 - 50 / 3, 40, 30 + 50 / 3, 40])
  })

  test('a corner point keeps zero handles and the curve passes through every point', () => {
    const pts: CurvePoint[] = [[0, 0, false], [40, 30, true], [80, 0, false], [120, 40, false], [160, 0, false]]
    const anchors = curvatureAnchors(pts, false)
    assert.deepEqual(anchors[1], [40, 30, 40, 30, 40, 30])
    const line = flatten([{ closed: false, anchors }])[0]!
    for (const [x, y] of pts) {
      let best = Infinity
      for (let i = 0; i + 1 < line.length; i += 2) best = Math.min(best, Math.hypot(line[i]! - x, line[i + 1]! - y))
      assert.ok(best < 1e-6, `${x},${y}`)
    }
  })

  test('closed paths smooth every point, including the first', () => {
    const anchors = curvatureAnchors([[0, 0, false], [40, 0, false], [40, 40, false], [0, 40, false]], true)
    for (const a of anchors) assert.ok(Math.hypot(a[4] - a[0], a[5] - a[1]) > 1)
    const [first] = anchors
    assert.ok(Math.abs(first![2] - first![0] + (first![4] - first![0])) < 1e-9)
  })
})

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { corridor, directionCost, edgePoint, NO_RIDGE, nodeCost, polylineLength, simplify, snapPoint, split, trace, wireSettings, type EdgeField, type FieldSource } from './liveWire.ts'
import type { Rect } from './types.ts'

interface Cell {
  readonly s: number
  readonly angle?: number
  readonly offset?: readonly [number, number]
}

function field(w: number, h: number, at: (x: number, y: number) => Cell | null): EdgeField {
  const data = new Uint8Array(w * h * 4)
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const c = at(x, y)
      const i = (y * w + x) * 4
      data[i + 2] = NO_RIDGE
      data[i + 3] = NO_RIDGE
      if (!c) continue
      data[i] = Math.round(c.s * 255)
      data[i + 1] = Math.round(((c.angle ?? 0) / Math.PI) * 256) & 255
      if (c.offset) {
        data[i + 2] = Math.round(c.offset[0] * 254) & 255
        data[i + 3] = Math.round(c.offset[1] * 254) & 255
      }
    }
  }
  return { x: 0, y: 0, w, h, data }
}

function sourceOf(f: EdgeField): FieldSource {
  return (r: Rect) => {
    const data = new Uint8Array(r.w * r.h * 4)
    for (let y = 0; y < r.h; y++) data.set(f.data.subarray(((r.y + y) * f.w + r.x) * 4, ((r.y + y) * f.w + r.x + r.w) * 4), y * r.w * 4)
    return { ...r, data }
  }
}

function xAt(points: readonly number[], y: number): number | null {
  for (let k = 2; k + 1 < points.length; k += 2) {
    const y0 = points[k - 1]!
    const y1 = points[k + 1]!
    if ((y0 - y) * (y1 - y) <= 0 && y0 !== y1) return points[k - 2]! + ((points[k]! - points[k - 2]!) * (y - y0)) / (y1 - y0)
  }
  return null
}

const verticalEdge = (column: number, offset: number) =>
  field(64, 64, (x) => {
    if (x === column) return { s: 0.9, offset: [offset, 0] }
    if (Math.abs(x - column) === 1) return { s: 0.45 }
    return null
  })

describe('live wire costs', () => {
  test('the direction term is zero along an edge and two thirds across it or without a tangent', () => {
    const along: [number, number] = [0, -1]
    assert.ok(Math.abs(directionCost(along, along, 0, 1)) < 1e-9)
    assert.ok(Math.abs(directionCost(along, along, 1, 0) - 2 / 3) < 1e-9)
    assert.equal(directionCost(null, along, 0, 1), 2 / 3)
    assert.ok(Math.abs(directionCost([0, 1], along, 0, -1)) < 1e-9)
  })

  test('a strong edge centre costs less than a flat pixel, and the pull grows away from the guide', () => {
    const edge = nodeCost(0.9, true, 0, 121, 0.1)
    const flat = nodeCost(0, false, 0, 121, 0.1)
    assert.ok(Math.abs(edge - (0.43 * 0.04 + 0.02)) < 1e-6)
    assert.ok(Math.abs(flat - 0.88) < 1e-6)
    assert.ok(nodeCost(0, false, 121, 121, 0.1) > flat)
    assert.ok(nodeCost(0.05, true, 0, 121, 0.1) > nodeCost(0.25, true, 0, 121, 0.1))
  })

  test('edge points sit at the stored sub-pixel centre only on ridges at least the contrast strong', () => {
    const f = field(4, 1, (x) => (x === 1 ? { s: 0.8, offset: [-0.5, 0.5] } : x === 2 ? { s: 0.05, offset: [0.5, 0] } : null))
    assert.deepEqual(edgePoint(f, 1, 0.1), [1, 1])
    assert.deepEqual(edgePoint(f, 2, 0.1), [2.5, 0.5])
    assert.deepEqual(edgePoint(f, 0, 0.1), [0.5, 0.5])
  })

  test('the corridor holds squared distances to the guide within the radius', () => {
    const near = corridor({ x: 0, y: 0, w: 20, h: 10 }, [2, 5, 18, 5], 3)
    assert.equal(near[5 * 20 + 10], 0.25)
    assert.ok(Math.abs(near[3 * 20 + 10]! - 2.25) < 1e-6)
    assert.equal(near[0], Infinity)
  })

  test('options are clamped to the options bar ranges', () => {
    assert.deepEqual(wireSettings(0, 0), { width: 1, contrast: 0.01 })
    assert.deepEqual(wireSettings(500, 250), { width: 256, contrast: 1 })
    assert.deepEqual(wireSettings(Number.NaN, Number.NaN), { width: 10, contrast: 0.1 })
  })
})

describe('live wire tracing', () => {
  test('the wire follows an edge near the pointer at its sub-pixel centre', () => {
    const f = verticalEdge(20, -0.25)
    const s = wireSettings(10, 10)
    const r = trace(sourceOf(f), 64, 64, [24.5, 5.5], [24.5, 58.5], [24.5, 20, 24.5, 40], s)
    assert.ok(r.complete)
    for (const y of [10, 20, 30, 40, 50]) {
      const x = xAt(r.points, y)
      assert.ok(x !== null && Math.abs(x - 20.25) < 0.01, `x ${x} at y ${y}`)
    }
  })

  test('the wire does not jump to an edge beyond the detection width', () => {
    const f = verticalEdge(20, 0)
    const r = trace(sourceOf(f), 64, 64, [40.5, 5.5], [40.5, 58.5], [40.5, 30], wireSettings(5, 10))
    for (let k = 0; k < r.points.length; k += 2) assert.ok(Math.abs(r.points[k]! - 40.5) <= 7, `x ${r.points[k]}`)
  })

  test('without edges the wire stays on the pointer path instead of cutting the corner', () => {
    const f = field(80, 80, () => null)
    const guide = [10.5, 40, 10.5, 70.5, 40, 70.5]
    const r = trace(sourceOf(f), 80, 80, [10.5, 10.5], [70.5, 70.5], guide, wireSettings(10, 10))
    let corner = Infinity
    for (let k = 2; k + 1 < r.points.length; k += 2) {
      const [ax, ay, bx, by] = [r.points[k - 2]!, r.points[k - 1]!, r.points[k]!, r.points[k + 1]!]
      const t = Math.min(1, Math.max(0, ((10.5 - ax) * (bx - ax) + (70.5 - ay) * (by - ay)) / ((bx - ax) ** 2 + (by - ay) ** 2)))
      corner = Math.min(corner, Math.hypot(ax + t * (bx - ax) - 10.5, ay + t * (by - ay) - 70.5))
    }
    assert.ok(corner < 17, `closest to the corner ${corner}`)
    for (let k = 0; k < r.points.length; k += 2) assert.ok(r.points[k]! <= 11.5 + 11.5 || r.points[k + 1]! >= 70.5 - 11.5)
  })

  test('missing edge tiles fall back to a straight piece and say so', () => {
    const r = trace(() => null, 64, 64, [1, 1], [30, 30], [], wireSettings(10, 10))
    assert.equal(r.complete, false)
    assert.deepEqual(r.points, [1, 1, 30, 30])
  })

  test('a fastening point snaps to the strongest ridge within the width', () => {
    const f = verticalEdge(20, 0.25)
    const src = sourceOf(f)
    const p = snapPoint(src, 64, 64, [24, 30.5], wireSettings(10, 10))
    assert.ok(p && Math.abs(p[0] - 20.75) < 0.01 && Math.abs(p[1] - 30.5) < 1e-9)
    assert.deepEqual(snapPoint(src, 64, 64, [40, 30], wireSettings(10, 10)), [40, 30])
  })
})

describe('polylines', () => {
  test('simplify keeps the ends and corners, split cuts pieces of at most the given length', () => {
    assert.deepEqual(simplify([0, 0, 1, 0.1, 2, 0, 2, 5], 0.5), [0, 0, 2, 0, 2, 5])
    const pieces = split([0, 0, 600, 0], 256)
    assert.equal(pieces.length, 3)
    assert.deepEqual(pieces[0], [0, 0, 256, 0])
    assert.deepEqual(pieces[2], [512, 0, 600, 0])
    assert.equal(polylineLength([0, 0, 3, 4, 3, 10]), 11)
  })
})

import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { describe, test } from 'node:test'
import { clipHole, clipHoleSteps, removeDilation, removeHole, removeHoleSteps, strokeCloses, type HoleStroke, type Steps } from './removeHole.ts'

interface FixtureCase {
  readonly name: string
  readonly canvas: readonly [number, number]
  readonly strokes: readonly HoleStroke[]
  readonly box: readonly [number, number, number, number]
  readonly area: number
  readonly fnv: number
}

const fixture = JSON.parse(readFileSync(new URL('../../../../native/tests/fixtures/remove-hole.json', import.meta.url), 'utf8')) as { cases: FixtureCase[] }

function fnv1a(bytes: Uint8Array): number {
  let h = 2166136261
  for (const v of bytes) h = Math.imul(h ^ v, 16777619) >>> 0
  return h
}

describe('removeHole agrees with the worker', () => {
  test('the shared fixture has every case', () => {
    assert.ok(fixture.cases.length >= 9)
  })
  for (const c of fixture.cases) {
    test(c.name, () => {
      const hole = removeHole(c.strokes, c.canvas[0], c.canvas[1])
      assert.ok(hole)
      assert.deepEqual([hole.x, hole.y, hole.w, hole.h], [...c.box])
      assert.equal(hole.area, c.area)
      assert.equal(fnv1a(hole.mask), c.fnv)
    })
  }
})

describe('removeHole rules', () => {
  test('dilation is a tenth of the size, clamped to 2..16', () => {
    assert.equal(removeDilation(5), 2)
    assert.equal(removeDilation(45), 5)
    assert.equal(removeDilation(500), 16)
  })

  test('a stroke closes when its ends are within twice the size', () => {
    assert.equal(strokeCloses({ size: 10, dabs: [0, 0, 100, 0, 100, 100, 0, 100, 0, 20] }), true)
    assert.equal(strokeCloses({ size: 10, dabs: [0, 0, 100, 0, 200, 0] }), false)
    assert.equal(strokeCloses({ size: 10, dabs: [0, 0, 5, 0] }), false)
  })

  test('the selection scales the hole the way the worker multiplies it', () => {
    const hole = removeHole([{ size: 10, dabs: [20, 20, 40, 20] }], 100, 100)!
    const bytes = new Uint8Array(30 * 100).fill(128)
    const clipped = clipHole(hole, { rect: { x: 0, y: 0, w: 30, h: 100 }, bytes })
    const at = (h: typeof hole, x: number, y: number) => h.mask[(y - h.y) * h.w + (x - h.x)]
    assert.equal(at(clipped, 25, 20), 128)
    assert.equal(at(clipped, 35, 20), 0)
    assert.equal(at(hole, 35, 20), 255)
    assert.ok(clipped.area < hole.area)
  })

  test('strokes outside the canvas give no hole', () => {
    assert.equal(removeHole([{ size: 10, dabs: [-100, -100, -60, -100] }], 50, 50), null)
  })

  test('the sliced steps give the same hole as one call and yield on a large stroke', () => {
    const dabs: number[] = []
    for (let i = 0; i <= 400; i++) dabs.push(4 + i * 4, 800 + Math.round(500 * Math.sin(i / 40)))
    const strokes = [{ size: 30, dabs }, { size: 12, dabs: [100, 100, 600, 120, 620, 700, 90, 690, 110, 110] }]
    const drain = <T>(steps: Steps<T>): { value: T; yields: number } => {
      let yields = 0
      for (;;) {
        const r = steps.next()
        if (r.done) return { value: r.value, yields }
        yields++
      }
    }
    const whole = removeHole(strokes, 1700, 1400)!
    const sliced = drain(removeHoleSteps(strokes, 1700, 1400))
    assert.ok(sliced.yields > 10)
    assert.deepEqual(sliced.value, whole)
    const bytes = new Uint8Array(900 * 1400).fill(200)
    const selection = { rect: { x: 0, y: 0, w: 900, h: 1400 }, bytes }
    const clipped = drain(clipHoleSteps(whole, selection))
    assert.ok(clipped.yields > 0)
    assert.deepEqual(clipped.value, clipHole(whole, selection))
  })
})

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { DabPath, FULL_PEN, INPUT_STRIDE, penOf, posed, type PoseSettings } from './dabs.ts'

const xs = (dabs: readonly number[]) => dabs.filter((_, i) => i % 2 === 0)

describe('DabPath spacing', () => {
  test('the first point is a dab and later dabs fall every spacing along the path', () => {
    const path = new DabPath(40)
    assert.equal(path.spacing, 10)
    assert.deepEqual(path.add(0, 0), [0, 0])
    assert.deepEqual(xs(path.add(35, 0)), [10, 20, 30])
    assert.deepEqual(xs(path.add(50, 0)), [40, 50])
    assert.deepEqual(xs(path.add(55, 0)), [])
    assert.deepEqual(xs(path.add(70, 0)), [60, 70])
    assert.equal(path.all.length / 2, 8)
  })

  test('spacing is measured along a diagonal and the remainder carries across segments', () => {
    const path = new DabPath(20, 0.5)
    path.add(0, 0)
    const dabs = path.add(30, 40)
    assert.equal(dabs.length / 2, 5)
    const last = [dabs[dabs.length - 2]!, dabs[dabs.length - 1]!]
    assert.ok(Math.abs(Math.hypot(last[0]!, last[1]!) - 50) < 1e-9)
  })

  test('a repeated point adds nothing; spacing never drops below one pixel', () => {
    const path = new DabPath(2, 0.1)
    assert.equal(path.spacing, 1)
    path.add(5, 5)
    assert.deepEqual(path.add(5, 5), [])
    assert.equal(path.add(8, 5).length / 2, 3)
  })

  test('hold repeats the last position and nothing before the stroke starts', () => {
    const path = new DabPath(10)
    assert.deepEqual(path.hold(), [])
    path.add(3, 4)
    assert.deepEqual(path.hold(), [3, 4])
  })
})

describe('DabPath pressure', () => {
  test('pressure is interpolated along the segment and recorded per dab', () => {
    const path = new DabPath(40)
    path.add(0, 0, { ...FULL_PEN, pressure: 0 })
    path.add(100, 0, { ...FULL_PEN, pressure: 1 })
    const pressures = path.inputs.filter((_, i) => i % INPUT_STRIDE === 0)
    assert.equal(pressures.length, path.all.length / 2)
    xs(path.all).forEach((x, i) => assert.ok(Math.abs(pressures[i]! - x / 100) < 1e-9))
  })

  test('a size curve shrinks the spacing with the size', () => {
    const path = new DabPath(40, 0.25, (pressure) => pressure)
    path.add(0, 0, { ...FULL_PEN, pressure: 0.5 })
    assert.deepEqual(xs(path.add(20, 0, { ...FULL_PEN, pressure: 0.5 })), [5, 10, 15, 20])
  })

  test('a size below one pixel falls back to the nominal spacing', () => {
    const path = new DabPath(40, 0.25, () => 0.01)
    path.add(0, 0)
    assert.deepEqual(xs(path.add(25, 0)), [10, 20])
  })
})

describe('pen input', () => {
  test('mouse input is full pressure; pen pressure is clamped', () => {
    assert.equal(penOf({ pointerType: 'mouse', pressure: 0.2 }), FULL_PEN)
    assert.equal(penOf({ pointerType: 'pen', pressure: 1.7 }).pressure, 1)
    assert.equal(penOf({ pointerType: 'pen', pressure: -1 }).pressure, 0)
  })

  test('the brush pose overrides mouse input and only overridden pen channels', () => {
    const pose: PoseSettings = { pose: true, poseTiltX: 50, poseTiltY: -20, poseOverrideTilt: false, posePressure: 0.3, poseOverridePressure: true, poseRotation: 90, poseOverrideRotation: false }
    const pen = { pressure: 0.8, tiltX: 10, tiltY: 5, twist: 45 }
    assert.deepEqual(posed(pen, false, pose), { pressure: 0.3, tiltX: 45, tiltY: -18, twist: 90 })
    assert.deepEqual(posed(pen, true, pose), { pressure: 0.3, tiltX: 10, tiltY: 5, twist: 45 })
    assert.equal(posed(pen, true, { ...pose, pose: false }), pen)
  })
})

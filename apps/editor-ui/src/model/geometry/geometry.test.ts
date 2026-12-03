import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { apply, corners, forward, invert, multiply, type Affine } from './affine.ts'
import { rectQuad8, warped, warpField, warpMapper, type WarpPlane } from './perspectiveWarp.ts'
import { apply3, homography, invert3, isAffine, rectQuad, toAffine, type Quad } from './projective.ts'

function near(actual: readonly number[], expected: readonly number[], eps = 1e-6): void {
  assert.equal(actual.length, expected.length)
  actual.forEach((v, i) => assert.ok(Math.abs(v - expected[i]!) <= eps, `index ${i}: ${v} vs ${expected[i]} (eps ${eps})`))
}

describe('affine', () => {
  const m: Affine = [1.5, 0.3, -0.7, 2, 12, -5]

  test('multiplying by the inverse gives the identity both ways', () => {
    const inv = invert(m)
    assert.ok(inv)
    near(multiply(m, inv), [1, 0, 0, 1, 0, 0])
    near(multiply(inv, m), [1, 0, 0, 1, 0, 0])
  })

  test('apply then apply the inverse returns the point', () => {
    const inv = invert(m)!
    for (const [x, y] of [[0, 0], [10, -3], [-250.5, 77.25]] as const) near(apply(inv, ...apply(m, x, y)), [x, y], 1e-9)
  })

  test('a singular matrix has no inverse', () => {
    assert.equal(invert([2, 4, 1, 2, 0, 0]), null)
    assert.equal(invert([0, 0, 0, 0, 3, 3]), null)
  })

  test('forward keeps the centre when only scaled and rotated, and moves it by the translation', () => {
    const bounds = { x: 10, y: 20, w: 100, h: 50 }
    near(apply(forward({ bounds, sx: 2, sy: 0.5, angle: 0.4, tx: 0, ty: 0 }), 60, 45), [60, 45], 1e-9)
    near(apply(forward({ bounds, sx: 1, sy: 1, angle: 1.1, tx: 7, ty: -3 }), 60, 45), [67, 42], 1e-9)
    near(corners({ bounds, sx: 1, sy: 1, angle: 0, tx: 0, ty: 0 }).flat(), [10, 20, 110, 20, 110, 70, 10, 70], 1e-9)
  })
})

describe('projective', () => {
  const src: Quad = rectQuad({ x: 0, y: 0, w: 200, h: 100 })
  const dst: Quad = [[10, 5], [190, 20], [210, 120], [-5, 90]]

  test('homography maps the four corners onto the destination quad', () => {
    const h = homography(src, dst)
    assert.ok(h)
    src.forEach((p, i) => near(apply3(h, p[0], p[1]), dst[i]!, 1e-6))
  })

  test('invert3 undoes the homography and the reverse homography agrees with it', () => {
    const h = homography(src, dst)!
    const inv = invert3(h)
    assert.ok(inv)
    const back = homography(dst, src)!
    for (const [x, y] of [[50, 50], [0, 0], [199, 99], [123.4, 7.5]] as const) {
      const [u, v] = apply3(h, x, y)
      near(apply3(inv, u, v), [x, y], 1e-6)
      near(apply3(back, u, v), [x, y], 1e-6)
    }
  })

  test('a quad mapped by an affine gives an affine homography equal to it', () => {
    const a: Affine = [1.2, 0.1, -0.3, 0.9, 4, 8]
    const moved = src.map(([x, y]) => apply(a, x, y)) as unknown as Quad
    const h = homography(src, moved)!
    assert.ok(isAffine(h))
    near(toAffine(h), a, 1e-9)
  })

  test('a degenerate quad has no homography', () => {
    assert.equal(homography(src, [[0, 0], [0, 0], [0, 0], [0, 0]]), null)
  })
})

describe('perspective warp', () => {
  const plane: WarpPlane = { src: rectQuad8(0, 0, 100, 100), dst: [10, 0, 110, 10, 100, 100, -5, 95] }

  test('forward then backward returns the point', () => {
    const fwd = warpMapper([plane], false)!
    const back = warpMapper([plane], true)!
    for (const [x, y] of [[50, 50], [10, 80], [90, 5]] as const) near(back(...fwd(x, y)), [x, y], 1e-6)
  })

  test('an unchanged plane is not warped and gives a zero field', () => {
    const same: WarpPlane = { src: rectQuad8(0, 0, 64, 32), dst: rectQuad8(0, 0, 64, 32) }
    assert.equal(warped([same]), false)
    assert.equal(warped([plane]), true)
    const field = warpField([same], 64, 32, 9)!
    assert.ok(field.d.every((v) => Math.abs(v) < 1e-4))
  })
})

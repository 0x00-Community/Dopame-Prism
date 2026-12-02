import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { apply, corners, forward, invert, multiply, type Affine } from './affine.ts'
import { rectQuad8, warped, warpField, warpMapper, type WarpPlane } from './perspectiveWarp.ts'
import { apply3, homography, invert3, isAffine, rectQuad, toAffine, type Quad } from './projective.ts'
import { forwardPoint, mlsRigid, puppetField, sourcePoint, type Pin } from './puppet.ts'
import { dragPoint, isIdentity, warpInverse, warpPoint, warpPreset } from './warp.ts'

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

describe('warp', () => {
  const box = { x: 10, y: 20, w: 300, h: 150 }

  test('the custom preset is the identity mesh and maps (u, v) linearly onto the box', () => {
    const pts = warpPreset(box, 'custom', 0)
    assert.equal(pts.length, 32)
    assert.ok(isIdentity(pts, box))
    near(warpPoint(pts, 0.25, 0.6), [10 + 75, 20 + 90], 1e-9)
  })

  test('warpInverse undoes warpPoint on a bent mesh', () => {
    for (const style of ['arc', 'bulge', 'flag'] as const) {
      const pts = warpPreset(box, style, 40)
      assert.ok(!isIdentity(pts, box))
      for (const [u, v] of [[0.5, 0.5], [0.1, 0.9], [0.8, 0.25]] as const) {
        const [x, y] = warpPoint(pts, u, v)
        const uv = warpInverse(pts, x, y)
        assert.ok(uv, `${style} ${u},${v}`)
        near(uv, [u, v], 1e-3)
      }
    }
  })

  test('dragging a corner moves it and its tangents by the same amount', () => {
    const pts = warpPreset(box, 'custom', 0)
    const moved = dragPoint(pts, 0, 5, -4)
    near(warpPoint(moved, 0, 0), [15, 16], 1e-9)
    near([moved[2]! - pts[2]!, moved[3]! - pts[3]!], [5, -4])
    near([moved[8]! - pts[8]!, moved[9]! - pts[9]!], [5, -4])
  })

  test('a point outside the mesh has no inverse', () => {
    assert.equal(warpInverse(warpPreset(box, 'custom', 0), -500, -500), null)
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

describe('puppet', () => {
  const pins: Pin[] = [
    { sx: 10, sy: 10, x: 14, y: 8 },
    { sx: 90, sy: 10, x: 95, y: 20 },
    { sx: 50, sy: 90, x: 45, y: 92 },
  ]

  test('pins map exactly onto their targets and back', () => {
    for (const p of pins) {
      near(forwardPoint(pins, p.sx, p.sy), [p.x, p.y], 1e-9)
      near(sourcePoint(pins, p.x, p.y), [p.sx, p.sy], 1e-9)
    }
  })

  test('one pin translates everything; no pins change nothing', () => {
    near(mlsRigid([[0, 0]], [[3, -2]], 40, 50), [43, 48])
    near(mlsRigid([], [], 40, 50), [40, 50])
  })

  test('a rigid motion of all pins is reproduced away from the pins and round-trips', () => {
    const angle = 0.3
    const rot = (x: number, y: number): [number, number] => [Math.cos(angle) * x - Math.sin(angle) * y + 7, Math.sin(angle) * x + Math.cos(angle) * y - 4]
    const rigid: Pin[] = [[0, 0], [100, 0], [0, 100], [100, 100]].map(([sx, sy]) => {
      const [x, y] = rot(sx!, sy!)
      return { sx: sx!, sy: sy!, x, y }
    })
    near(forwardPoint(rigid, 37, 61), rot(37, 61), 1e-6)
    near(sourcePoint(rigid, ...forwardPoint(rigid, 37, 61)), [37, 61], 1e-6)
  })

  test('the field is zero when the pins have not moved', () => {
    const still: Pin[] = [{ sx: 5, sy: 5, x: 5, y: 5 }, { sx: 60, sy: 30, x: 60, y: 30 }]
    const field = puppetField(still, 64, 32, 17)
    assert.equal(field.d.length, field.gw * field.gh * 2)
    assert.ok(field.d.every((v) => Math.abs(v) < 1e-4))
  })
})

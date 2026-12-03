import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { anchors, dragNode, dragSurface, handlesOf, identityMesh, isIdentity, meshInverse, meshPoint, patchControl, patchInverse, shownHandles, splitMesh } from './warp.ts'
import { bendAfterDrag, fitError, fitMesh, regrid, styleMapper, styleMesh } from './warpFit.ts'
import { TEXT_WARP_STYLES, type TextWarp } from './warpStyles.ts'

function near(actual: readonly number[], expected: readonly number[], eps = 1e-6): void {
  assert.equal(actual.length, expected.length)
  actual.forEach((v, i) => assert.ok(Math.abs(v - expected[i]!) <= eps, `index ${i}: ${v} vs ${expected[i]} (eps ${eps})`))
}

const box = { x: 10, y: 20, w: 300, h: 150 }
const styled = (style: TextWarp['style'], bend = 0.5): TextWarp => ({ style, bend, horizontal: 0, vertical: 0, orientation: 'horizontal' })

describe('warp mesh', () => {
  test('the identity mesh maps (s, t) linearly onto the box for any grid', () => {
    for (const [c, r] of [[1, 1], [3, 3], [4, 2], [5, 5]] as const) {
      const m = identityMesh(box, c, r)
      assert.equal(m.points.length, (3 * c + 1) * (3 * r + 1) * 2)
      assert.ok(isIdentity(m, box))
      near(meshPoint(m, 0.25, 0.6), [10 + 75, 20 + 90], 1e-9)
      near(meshInverse(m, 85, 110)!, [0.25, 0.6], 1e-4)
    }
  })

  test('a 1 x 1 mesh keeps the old 16-point layout', () => {
    const m = identityMesh(box, 1, 1)
    near(patchControl(m, 0, 0), m.points)
    near(m.points.slice(0, 4), [10, 20, 110, 20])
  })

  test('meshInverse undoes meshPoint on a bent 3 x 2 mesh', () => {
    const m = styleMesh(styled('wave'), box, 3, 2).mesh
    assert.ok(!isIdentity(m, box))
    for (const [s, t] of [[0.5, 0.5], [0.1, 0.9], [0.8, 0.25], [0.34, 0.5]] as const) {
      const [x, y] = meshPoint(m, s, t)
      near(meshInverse(m, x, y)!, [s, t], 1e-3)
    }
    assert.equal(meshInverse(m, -500, -500), null)
  })

  test('dragging an anchor moves it with its handles; dragging the surface moves the point under the cursor', () => {
    const m = identityMesh(box, 3, 3)
    const centre = anchors(m)[5]!
    const moved = dragNode(m, centre, 5, -4)
    for (const k of [centre, ...handlesOf(m, centre)]) near([moved.points[k * 2]! - m.points[k * 2]!, moved.points[k * 2 + 1]! - m.points[k * 2 + 1]!], [5, -4])
    assert.equal(handlesOf(m, centre).length, 4)
    const dragged = dragSurface(m, 0.5, 0.5, 12, 7)
    near(meshPoint(dragged, 0.5, 0.5), [10 + 150 + 12, 20 + 75 + 7], 1e-6)
    near(meshPoint(dragged, 0, 0), [10, 20], 1e-9)
    assert.equal(shownHandles(identityMesh(box, 1, 1), null).length, 8)
    assert.equal(shownHandles(m, null).length, 0)
    assert.equal(shownHandles(m, centre).length, 4)
  })

  test('splitting keeps the surface and adds a column, a row or both at the click', () => {
    const m = styleMesh(styled('arc'), box, 1, 1).mesh
    for (const kind of ['vertical', 'horizontal', 'cross'] as const) {
      const out = splitMesh(m, kind, 0.3, 0.6)
      assert.equal(out.cols, m.cols + (kind === 'horizontal' ? 0 : 1))
      assert.equal(out.rows, m.rows + (kind === 'vertical' ? 0 : 1))
      for (const [s, t] of [[0.1, 0.1], [0.3, 0.6], [0.7, 0.9], [0.45, 0.2]] as const) near(meshPoint(out, s, t), meshPoint(m, s, t), 1e-9)
    }
    const split = splitMesh(identityMesh(box, 1, 1), 'cross', 0.3, 0.6)
    near(split.us, [0, 0.3, 1])
    assert.ok(isIdentity(split, box))
  })

  test('a 3 x 3 identity grid samples the same source as a single patch', () => {
    const one = identityMesh(box, 1, 1)
    const nine = identityMesh(box, 3, 3)
    for (const [x, y] of [[20, 30], [160, 95], [300, 160]] as const) near(meshInverse(nine, x, y)!, patchInverse(one.points, x, y)!, 1e-4)
  })
})

describe('warp styles', () => {
  test('every fitted style is within 0.5 px of warpMapper on a 400 x 300 box', () => {
    const big = { x: 0, y: 0, w: 400, h: 300 }
    for (const s of TEXT_WARP_STYLES) {
      if (s.id === 'none') continue
      for (const bend of [0.5, -0.5]) {
        const style = { ...styled(s.id, bend), horizontal: s.id === 'wave' ? 0.3 : 0 }
        const { mesh } = styleMesh(style, big, 1, 1)
        const err = fitError(mesh, styleMapper(style, big), 40)
        assert.ok(err <= 0.5, `${s.id} bend ${bend}: ${err.toFixed(3)} px on ${mesh.cols} x ${mesh.rows}`)
      }
    }
  })

  test('smooth styles fit on the user grid itself; kinked ones refine it', () => {
    assert.equal(styleMesh(styled('bulge'), box, 1, 1).mesh.cols, 1)
    assert.equal(styleMesh(styled('arch'), box, 4, 4).mesh.cols, 4)
    assert.ok(styleMesh(styled('twist'), box, 1, 1).mesh.cols > 1)
    assert.ok(styleMesh(styled('fisheye', 0), box, 2, 2).mesh.cols === 2)
  })

  test('vertical orientation and distortion change the shape; bend 0 is the identity', () => {
    assert.ok(isIdentity(styleMesh(styled('arc', 0), box, 1, 1).mesh, box))
    const h = styleMesh(styled('flag'), box, 1, 1).mesh
    const v = styleMesh({ ...styled('flag'), orientation: 'vertical' }, box, 1, 1).mesh
    assert.ok(Math.abs(meshPoint(h, 0.25, 0)[1] - meshPoint(v, 0.25, 0)[1]) > 1)
    const plain = styleMesh(styled('arc'), box, 1, 1).mesh
    const skewed = styleMesh({ ...styled('arc'), horizontal: 0.5 }, box, 1, 1).mesh
    assert.ok(Math.hypot(...meshPoint(skewed, 1, 1).map((p, k) => p - meshPoint(plain, 1, 1)[k]!)) > 1)
  })

  test('regrid keeps the shape and fitMesh reproduces an affine map exactly', () => {
    const m = styleMesh(styled('bulge', 0.3), box, 1, 1).mesh
    const four = regrid(m, 4, 4)
    assert.equal(four.cols, 4)
    for (const [s, t] of [[0.2, 0.3], [0.5, 0.5], [0.9, 0.1]] as const) near(meshPoint(four, s, t), meshPoint(m, s, t), 1e-6)
    const affine = fitMesh((s, t) => [3 + 2 * s + t, 5 + s - 4 * t], 2, 3)
    assert.ok(affine.error < 1e-9)
  })

  test('dragging the bend handle up bends further and stays within -100..100 %', () => {
    const s = styled('arc', 0.2)
    assert.ok(bendAfterDrag(s, box, s.bend, 0, -30) > 0.2)
    assert.equal(bendAfterDrag(s, box, s.bend, 0, -1000), 1)
    assert.equal(bendAfterDrag({ ...s, orientation: 'vertical' }, box, s.bend, 1000, 0), -1)
  })
})

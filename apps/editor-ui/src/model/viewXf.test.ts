import { test } from 'node:test'
import assert from 'node:assert/strict'
import { alignPan, docToScreen, isWholeMagnification, rotateDelta, rotateScreen, screenToDoc, sharpSampling, sharpWeight, unrotateScreen, viewAngle, viewRotationMatrix, visibleDocRect } from './viewXf.ts'

const close = (a: readonly number[], b: readonly number[], eps = 1e-9) => {
  assert.equal(a.length, b.length)
  a.forEach((v, i) => assert.ok(Math.abs(v - b[i]!) < eps, `${a} vs ${b}`))
}

test('flip mirrors the screen about the canvas centre', () => {
  const view = { zoom: 1, panX: 10, panY: 20, rotation: 0, flip: true }
  close(docToScreen(view, 1, 800, 600, 0, 0), [790, 20])
  close(docToScreen(view, 1, 800, 600, 5, 7), [785, 27])
  close(screenToDoc(view, 1, 800, 600, 785, 27), [5, 7])
})

test('flip pivot uses the rounded canvas size the display uses', () => {
  const view = { zoom: 1, panX: 0, panY: 0, rotation: 0, flip: true }
  close(docToScreen(view, 1, 800.4, 600, 0, 0), [800, 0])
})

test('screenToDoc inverts docToScreen for every rotation and flip', () => {
  for (const flip of [false, true]) {
    for (const rotation of [0, 15, -90, 133.5, 180]) {
      const view = { zoom: 1.75, panX: 33.25, panY: -12.5, rotation, flip }
      const [sx, sy] = docToScreen(view, 2, 1600, 1000, 123.5, 45.25)
      close(screenToDoc(view, 2, 1600, 1000, sx, sy), [123.5, 45.25], 1e-6)
      close(unrotateScreen(view, 1600, 1000, ...rotateScreen(view, 1600, 1000, 70, 90)), [70, 90], 1e-6)
    }
  }
})

test('the canvas matrix matches rotateScreen', () => {
  const view = { zoom: 1, panX: 0, panY: 0, rotation: 30, flip: true }
  const [a, b, c, d, e, f] = viewRotationMatrix(view, 640, 480)
  close([a * 12 + c * 34 + e, b * 12 + d * 34 + f], rotateScreen(view, 640, 480, 12, 34))
})

test('a screen drag moves the image with the pointer when flipped', () => {
  const view = { zoom: 2, panX: 100, panY: 50, rotation: 25, flip: true }
  const before = docToScreen(view, 1, 900, 700, 40, 30)
  const [dx, dy] = rotateDelta(view, 13, -7)
  const moved = { ...view, panX: view.panX + dx, panY: view.panY + dy }
  close(docToScreen(moved, 1, 900, 700, 40, 30), [before[0] + 13, before[1] - 7], 1e-6)
})

test('flip plus negated rotation is the screen mirror of the old view', () => {
  const a = { zoom: 1.5, panX: 40, panY: 30, rotation: 20, flip: false }
  const b = { ...a, rotation: -20, flip: true }
  const [x, y] = docToScreen(a, 1, 1000, 800, 77, 55)
  close(docToScreen(b, 1, 1000, 800, 77, 55), [1000 - x, y], 1e-6)
})

test('visible rect is unchanged by a flip about the centre of a centred view', () => {
  const view = { zoom: 1, panX: 100, panY: 0, rotation: 0 }
  const r = visibleDocRect({ ...view, flip: true }, 1, 1000, 500)
  close([r.x0, r.x1], [-100, 900])
})

test('pan aligns to whole device pixels unless the view is rotated', () => {
  close(alignPan({ zoom: 1, panX: 0, panY: 0, rotation: 0 }, 10.5, -3.4), [11, -3])
  close(alignPan({ zoom: 1, panX: 0, panY: 0, rotation: 0, flip: true }, 10.4, 2.6), [10, 3])
  close(alignPan({ zoom: 1, panX: 0, panY: 0, rotation: 12 }, 10.4, 2.6), [10.4, 2.6])
})

test('aligned pan at whole zoom puts texel edges on device pixel edges', () => {
  for (const dpr of [1, 2]) {
    for (const zoom of [1, 2, 3, 0.5].filter((z) => Number.isInteger(z * dpr))) {
      const [px, py] = alignPan({ zoom, panX: 0, panY: 0 }, 123.37, 45.81)
      const view = { zoom, panX: px, panY: py, rotation: 0 }
      for (const flip of [false, true]) {
        const [sx, sy] = docToScreen({ ...view, flip }, dpr, 1501, 900, 17, 9)
        assert.equal(sx, Math.round(sx))
        assert.equal(sy, Math.round(sy))
      }
    }
  }
})

test('sharp weight snaps at texel centres and ramps over one device pixel', () => {
  assert.equal(sharpWeight(0, 3), 0)
  assert.equal(sharpWeight(1 / 6, 3), 0)
  assert.equal(sharpWeight(5 / 6, 3), 1)
  assert.equal(sharpWeight(0.5, 3), 0.5)
  assert.equal(sharpWeight(0.25, 1), 0.25)
  close([sharpWeight(0.5 + 0.5 / 4, 4)], [1])
})

test('sharp sampling only between whole magnifications or when rotated', () => {
  assert.equal(isWholeMagnification(2), true)
  assert.equal(isWholeMagnification(1.3333), false)
  assert.equal(sharpSampling({ zoom: 1, panX: 0, panY: 0 }, 1), false)
  assert.equal(sharpSampling({ zoom: 1, panX: 0, panY: 0 }, 2), false)
  assert.equal(sharpSampling({ zoom: 0.5, panX: 0, panY: 0 }, 2), false)
  assert.equal(sharpSampling({ zoom: 4 / 3, panX: 0, panY: 0 }, 1), true)
  assert.equal(sharpSampling({ zoom: 2 / 3, panX: 0, panY: 0 }, 2), true)
  assert.equal(sharpSampling({ zoom: 2, panX: 0, panY: 0, rotation: 15 }, 1), true)
  assert.equal(sharpSampling({ zoom: 2, panX: 0, panY: 0, flip: true }, 1), false)
  assert.equal(sharpSampling({ zoom: 0.667, panX: 0, panY: 0 }, 1), false)
})

test('brush tip angle mirrors when the view is flipped', () => {
  assert.equal(viewAngle({ zoom: 1, panX: 0, panY: 0, rotation: 10 }, 30), 20)
  assert.equal(viewAngle({ zoom: 1, panX: 0, panY: 0, rotation: 10, flip: true }, 30), -40)
})

import { describe, test } from 'node:test'
import assert from 'node:assert/strict'
import { CONTOUR_PRESETS, LINEAR_CONTOUR, contourAt, movePoint, removePoint, toggleCorner, withPoint } from './contours.ts'
import { isEffectChannel, parseEffectId } from './layerTree.ts'

describe('contours', () => {
  test('presets pass through their points and stay in range', () => {
    assert.equal(CONTOUR_PRESETS.length, 10)
    for (const c of CONTOUR_PRESETS) {
      for (const p of c.points) assert.ok(Math.abs(contourAt(c, p[0]) - p[1]) < 1e-9, `${c.name} ${p[0]}`)
      for (let x = 0; x <= 255; x += 5) {
        const y = contourAt(c, x)
        assert.ok(y >= 0 && y <= 255)
      }
      for (let i = 1; i < c.points.length; i++) assert.ok(c.points[i]![0] > c.points[i - 1]![0])
    }
  })

  test('linear is the identity and corner points make straight segments', () => {
    for (let x = 0; x <= 255; x += 17) assert.ok(Math.abs(contourAt(LINEAR_CONTOUR, x) - x) < 1e-9)
    const cone = CONTOUR_PRESETS.find((c) => c.name === 'Cone')!
    assert.ok(Math.abs(contourAt(cone, 63.75) - 127.5) < 1e-9)
  })

  test('editing keeps ends pinned and x increasing', () => {
    let c = withPoint(LINEAR_CONTOUR, 100, 30)
    assert.equal(c.points.length, 3)
    assert.equal(c.name, 'Custom')
    c = movePoint(c, 1, 300, 300)
    assert.deepEqual(c.points[1], [254, 255])
    c = movePoint(c, 0, 50, 40)
    assert.deepEqual(c.points[0], [0, 40])
    c = toggleCorner(c, 1)
    assert.equal(c.points[1]!.length, 3)
    assert.equal(removePoint(c, 0).points.length, 3)
    assert.equal(removePoint(c, 1).points.length, 2)
  })
})

describe('effect channels', () => {
  test('instance channels parse, first overlays stay with the layer', () => {
    assert.equal(isEffectChannel('shadow~2'), true)
    assert.equal(isEffectChannel('color_overlay~4'), true)
    assert.equal(isEffectChannel('color_overlay'), false)
    assert.equal(isEffectChannel('gradient_overlay'), false)
    assert.equal(isEffectChannel('shadow~x'), false)
    assert.deepEqual(parseEffectId('L7::stroke~3'), { layer: 'L7', channel: 'stroke~3' })
  })
})

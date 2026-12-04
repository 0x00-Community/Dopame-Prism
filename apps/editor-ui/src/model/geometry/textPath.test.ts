import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { Subpath } from '../wire/snapshot.ts'
import type { TextPath } from '../wire/text.ts'
import { dragMarker, flattenSubpath, hitMarker, insideSubpaths, markerAt, project, sampleAt, shapeSubpaths, textPathSpan, typePathTarget } from './textPath.ts'

const straight: Subpath = { closed: false, anchors: [[0, 100, 0, 100, 0, 100], [200, 100, 200, 100, 200, 100]] }
const circle = shapeSubpaths({ kind: 'ellipse', x: 50, y: 50, w: 100, h: 100, fill: null })[0]!

function close(a: number, b: number, eps: number, what: string): void {
  assert.ok(Math.abs(a - b) <= eps, `${what}: ${a} vs ${b} (eps ${eps})`)
}

describe('text path geometry', () => {
  test('flattening follows the worker step rule: one step per straight segment, a circle close to 2πr', () => {
    const line = flattenSubpath(straight)
    assert.equal(line.x.length, 2)
    assert.equal(line.length, 200)
    const ring = flattenSubpath(circle)
    close(ring.length, Math.PI * 100, 0.2, 'circle length')
    assert.equal(ring.closed, true)
  })

  test('sampling clamps open paths, wraps closed ones and gives the tangent angle', () => {
    const line = flattenSubpath(straight)
    const mid = sampleAt(line, 50)
    assert.deepEqual([mid.x, mid.y, mid.angle], [50, 100, 0])
    const ring = flattenSubpath(circle)
    const a = sampleAt(ring, 10)
    const b = sampleAt(ring, 10 + ring.length)
    close(a.x, b.x, 1e-9, 'wrapped x')
    close(a.y, b.y, 1e-9, 'wrapped y')
    const start = sampleAt(ring, 0)
    close(start.x, 150, 1e-9, 'ellipse starts at its rightmost point')
    close(start.angle, Math.PI / 2, 0.05, 'and runs clockwise on screen')
  })

  test('projection gives arc length, distance and the side: negative on the side type sits on', () => {
    const line = flattenSubpath(straight)
    const above = project(line, 30, 90)!
    assert.deepEqual([above.s, above.d], [30, 10])
    assert.ok(above.side < 0)
    assert.ok(project(line, 30, 110)!.side > 0)
  })

  test('the type tool targets a stroke within tolerance, else the inside of a closed path', () => {
    const groups = [[straight], [circle]]
    const on = typePathTarget(groups, 120, 102, 4, true)
    assert.ok(on && on.mode === 'on')
    close(on.mode === 'on' ? on.s : 0, 120, 1e-9, 'click arc length')
    const inside = typePathTarget(groups, 100, 80, 4, true)
    assert.ok(inside && inside.mode === 'in' && inside.subpaths.length === 1)
    assert.equal(typePathTarget(groups, 100, 80, 4, false), null)
    assert.equal(typePathTarget(groups, 5, 5, 4, true), null)
    assert.ok(insideSubpaths([circle], 100, 100))
    assert.ok(!insideSubpaths([circle], 51, 51))
  })

  test('the span and markers follow start and end, wrapping on closed paths', () => {
    const open: TextPath = { mode: 'on', subpaths: [straight], start: 20, end: 150 }
    assert.deepEqual(textPathSpan(open, flattenSubpath(straight)), { from: 20, to: 150 })
    assert.deepEqual(textPathSpan({ mode: 'on', subpaths: [straight], start: 300 }, flattenSubpath(straight)), { from: 200, to: 200 })
    const ring = flattenSubpath(circle)
    const wrapped = textPathSpan({ mode: 'on', subpaths: [circle], start: 300, end: 20 }, ring)
    close(wrapped.from, 300, 1e-9, 'closed start')
    close(wrapped.to - wrapped.from, ring.length - 280, 1e-9, 'span across the seam')
    assert.equal(textPathSpan({ mode: 'on', subpaths: [circle], start: 40 }, ring).to - 40, ring.length)
    assert.deepEqual(markerAt(open, 'start'), { x: 20, y: 100, angle: 0 })
    assert.deepEqual(markerAt(open, 'end'), { x: 150, y: 100, angle: 0 })
    assert.equal(hitMarker(open, 22, 101, 4), 'start')
    assert.equal(hitMarker(open, 149, 98, 4), 'end')
    assert.equal(hitMarker(open, 80, 100, 4), null)
    assert.equal(markerAt({ mode: 'in', subpaths: [circle] }, 'start'), null)
  })

  test('dragging a marker moves it along the path, keeps start before end and flips across the path', () => {
    const open: TextPath = { mode: 'on', subpaths: [straight], start: 20, end: 150, flip: false }
    assert.deepEqual(dragMarker(open, 'start', 60, 97, 6), { ...open, start: 60 })
    assert.deepEqual(dragMarker(open, 'start', 180, 97, 6), { ...open, start: 150 })
    assert.deepEqual(dragMarker(open, 'end', 10, 97, 6), { ...open, end: 20 })
    assert.equal(dragMarker(open, 'start', 60, 120, 6).flip, true)
    assert.equal(dragMarker({ ...open, flip: true }, 'start', 60, 103, 6).flip, true)
    assert.equal(dragMarker({ ...open, flip: true }, 'start', 60, 80, 6).flip, false)
    const ring: TextPath = { mode: 'on', subpaths: [circle], start: 0 }
    const moved = dragMarker(ring, 'start', 100, 155, 50)
    assert.equal(moved.end, undefined)
    close(moved.start!, flattenSubpath(circle).length / 4, 0.5, 'quarter way round')
  })

  test('shape layers become subpaths: ellipse curves, stars, rotated rectangles and open lines', () => {
    assert.equal(circle.anchors.length, 4)
    const star = shapeSubpaths({ kind: 'polygon', x: 0, y: 0, w: 100, h: 100, sides: 5, star: 0.5, fill: null })[0]!
    assert.equal(star.anchors.length, 10)
    close(star.anchors[0]![1], 0, 1e-9, 'star tip at the top')
    const turned = shapeSubpaths({ kind: 'rect', x: 0, y: 0, w: 100, h: 50, angle: 90, fill: null })[0]!
    close(turned.anchors[0]![0], 75, 1e-9, 'rotated corner x')
    close(turned.anchors[0]![1], -25, 1e-9, 'rotated corner y')
    const rounded = shapeSubpaths({ kind: 'rounded_rect', x: 0, y: 0, w: 100, h: 50, radius: 10, fill: null })[0]!
    assert.equal(rounded.anchors.length, 8)
    close(flattenSubpath(rounded).length, 2 * (80 + 30) + 2 * Math.PI * 10, 0.1, 'rounded rectangle perimeter')
    const line = shapeSubpaths({ kind: 'line', x: 0, y: 0, w: 30, h: 40, fill: null })[0]!
    assert.equal(line.closed, false)
    assert.deepEqual(shapeSubpaths({ kind: 'rect', x: 0, y: 0, w: 0, h: 10, fill: null }), [])
  })
})

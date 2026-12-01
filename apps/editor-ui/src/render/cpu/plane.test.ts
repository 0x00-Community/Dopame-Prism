import { test } from 'node:test'
import assert from 'node:assert/strict'
import { chunkLayout } from './plane.ts'

test('chunks cover the plane once and each overlaps its right and lower neighbours by the apron', () => {
  const chunks = chunkLayout(1000, 600, 512, 4)
  assert.equal(chunks.length, 4)
  const [a, b, c, d] = chunks as [(typeof chunks)[0], (typeof chunks)[0], (typeof chunks)[0], (typeof chunks)[0]]
  assert.deepEqual([a.x0, a.y0, a.x1, a.y1, a.cx, a.cy, a.cw, a.ch, a.dw, a.dh], [0, 0, 512, 512, 0, 0, 516, 516, 516, 516])
  assert.deepEqual([b.x0, b.x1, b.cx, b.cw, b.dw], [512, 1000, 508, 492, 488])
  assert.deepEqual([c.y0, c.y1, c.cy, c.ch, c.dh], [512, 600, 508, 92, 88])
  assert.deepEqual([d.cx, d.cy, d.cw, d.ch], [508, 508, 492, 92])
  let covered = 0
  for (const k of chunks) covered += (k.x1 - k.x0) * (k.y1 - k.y0)
  assert.equal(covered, 1000 * 600)
})

test('a plane smaller than one step is a single chunk without apron', () => {
  assert.deepEqual(chunkLayout(300, 200, 2048, 4), [{ x0: 0, y0: 0, x1: 300, y1: 200, cx: 0, cy: 0, cw: 300, ch: 200, dw: 300, dh: 200 }])
})

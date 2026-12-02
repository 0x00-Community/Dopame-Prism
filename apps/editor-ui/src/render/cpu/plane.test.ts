import { test } from 'node:test'
import assert from 'node:assert/strict'
import { chunkAt, type ChunkRect } from './plane.ts'

function chunkLayout(width: number, height: number, step: number, apron: number): ChunkRect[] {
  const out: ChunkRect[] = []
  for (let j = 0; j * step < height; j++) {
    for (let i = 0; i * step < width; i++) out.push(chunkAt(i, j, width, height, step, apron))
  }
  return out
}

test('chunks start on the grid, cover the plane once and reach the apron past their right and lower edges', () => {
  const chunks = chunkLayout(1000, 600, 512, 4)
  assert.equal(chunks.length, 4)
  const [a, b, c, d] = chunks as [(typeof chunks)[0], (typeof chunks)[0], (typeof chunks)[0], (typeof chunks)[0]]
  assert.deepEqual([a.x0, a.y0, a.x1, a.y1, a.cw, a.ch], [0, 0, 512, 512, 516, 516])
  assert.deepEqual([b.x0, b.x1, b.cw, b.ch], [512, 1000, 492, 516])
  assert.deepEqual([c.y0, c.y1, c.cw, c.ch], [512, 600, 516, 92])
  assert.deepEqual([d.x0, d.y0, d.cw, d.ch], [512, 512, 492, 92])
  let covered = 0
  for (const k of chunks) covered += (k.x1 - k.x0) * (k.y1 - k.y0)
  assert.equal(covered, 1000 * 600)
  for (const k of chunks) assert.deepEqual([k.cw - (k.x1 - k.x0), k.ch - (k.y1 - k.y0)], [4, 4])
})

test('a plane smaller than one step is a single chunk with the apron as edge padding', () => {
  assert.deepEqual(chunkLayout(300, 200, 2048, 4), [{ x0: 0, y0: 0, x1: 300, y1: 200, cw: 304, ch: 204 }])
})

import assert from 'node:assert/strict'
import { test } from 'node:test'
import { centrePin, guideDash, handleDot } from './blurGallery.ts'

test('guide dashes scale with the device pixel ratio', () => {
  assert.deepEqual(guideDash(2, true), [12, 10])
  assert.deepEqual(guideDash(2, false), [])
})

test('handle dots are filled discs with a dark outline at the mapped point', () => {
  const calls: string[] = []
  const ctx = {
    set fillStyle(v: string) {
      calls.push(`fill=${v}`)
    },
    set strokeStyle(v: string) {
      calls.push(`stroke=${v}`)
    },
    beginPath: () => calls.push('begin'),
    arc: (...a: number[]) => calls.push(`arc(${a.slice(0, 3).join(',')})`),
    fill: () => calls.push('fill'),
    stroke: () => calls.push('stroke'),
  } as unknown as CanvasRenderingContext2D
  const dot = handleDot(ctx, (x, y) => [x * 2, y * 2], 2)
  centrePin(dot, [5, 6])
  assert.deepEqual(calls, [
    'fill=rgba(255,255,255,0.95)', 'begin', 'arc(10,12,14)', 'fill', 'stroke=rgba(0,0,0,0.7)', 'stroke',
    'fill=rgba(45,123,229,1)', 'begin', 'arc(10,12,6)', 'fill', 'stroke=rgba(0,0,0,0.7)', 'stroke',
  ])
})

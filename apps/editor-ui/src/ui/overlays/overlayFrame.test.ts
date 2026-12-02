import { test } from 'node:test'
import assert from 'node:assert/strict'
import { beginOverlay, docToOverlay, type OverlaySurface } from './overlayFrame.ts'

function fakeSurface(width: number, height: number, withContext = true): { surface: OverlaySurface; calls: string[] } {
  const calls: string[] = []
  const ctx = {
    setTransform: (...a: number[]) => calls.push(`setTransform(${a.join(',')})`),
    clearRect: (...a: number[]) => calls.push(`clearRect(${a.join(',')})`),
  } as unknown as CanvasRenderingContext2D
  const surface: OverlaySurface = {
    width,
    height,
    getContext: () => (withContext ? ctx : null),
  }
  return { surface, calls }
}

test('beginOverlay sizes the backing store to the rounded device size and clears it', () => {
  const { surface, calls } = fakeSurface(10, 10)
  const frame = beginOverlay(surface, { width: 100.4, height: 50.2 }, 1.5)
  assert.ok(frame)
  assert.equal(surface.width, 151)
  assert.equal(surface.height, 75)
  assert.equal(frame.w, 151)
  assert.equal(frame.h, 75)
  assert.equal(frame.dpr, 1.5)
  assert.deepEqual(calls, ['setTransform(1,0,0,1,0,0)', 'clearRect(0,0,151,75)'])
})

test('beginOverlay applies the view rotation only for a transformed view', () => {
  const plain = fakeSurface(200, 100)
  beginOverlay(plain.surface, { width: 200, height: 100 }, 1, { zoom: 1, panX: 0, panY: 0 })
  assert.equal(plain.calls.length, 2)
  const rotated = fakeSurface(200, 100)
  beginOverlay(rotated.surface, { width: 200, height: 100 }, 1, { zoom: 1, panX: 0, panY: 0, rotation: 90 })
  assert.equal(rotated.calls.length, 3)
  assert.match(rotated.calls[2]!, /^setTransform\(/)
})

test('beginOverlay gives up without a 2D context', () => {
  const { surface } = fakeSurface(1, 1, false)
  assert.equal(beginOverlay(surface, { width: 4, height: 4 }, 2), null)
  assert.equal(surface.width, 8)
})

test('docToOverlay maps document pixels to device pixels', () => {
  const at = docToOverlay({ zoom: 0.5, panX: 10, panY: 20 }, 2)
  assert.deepEqual(at(100, 40), [110, 60])
})

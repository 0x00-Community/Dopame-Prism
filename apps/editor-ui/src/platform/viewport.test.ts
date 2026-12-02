import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { setViewport, viewport, viewportPort, type ViewportPort } from './viewport.ts'

describe('ViewportPort', () => {
  test('viewport forwards size, ratio and redraws to the injected port', () => {
    const before = viewportPort()
    let redraws = 0
    const port: ViewportPort = { width: 800, height: 600, dpr: 2, invalidate: () => redraws++ }
    setViewport(port)
    assert.equal(viewportPort(), port)
    assert.deepEqual([viewport.width, viewport.height, viewport.dpr], [800, 600, 2])
    viewport.invalidate()
    viewport.invalidate()
    assert.equal(redraws, 2)
    const resized = { ...port, width: 1024 }
    setViewport(resized)
    assert.equal(viewport.width, 1024)
    const held = viewport.invalidate
    held()
    assert.equal(redraws, 3)
    setViewport(before)
  })
})

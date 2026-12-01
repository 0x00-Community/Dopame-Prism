import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { viaCopyPlan } from './viaCopy.ts'

describe('Layer via Copy / Cut', () => {
  test('a selection on a pixel layer copies or cuts only the selected pixels', () => {
    assert.deepEqual(viaCopyPlan('raster', false, true), { kind: 'pixels' })
    assert.deepEqual(viaCopyPlan('raster', true, true), { kind: 'pixels' })
  })

  test('without a selection ⌘J duplicates the layer and ⇧⌘J does nothing', () => {
    for (const kind of ['raster', 'text', 'group']) {
      assert.deepEqual(viaCopyPlan(kind, false, false), { kind: 'duplicate' }, kind)
      assert.deepEqual(viaCopyPlan(kind, true, false), { kind: 'none' }, kind)
    }
  })

  test('layers without editable pixels are duplicated whole by Layer via Copy', () => {
    for (const kind of ['text', 'shape', 'smart', 'fill', 'adjustment', 'group']) assert.deepEqual(viaCopyPlan(kind, false, true), { kind: 'duplicate' }, kind)
  })

  test('Layer via Cut refuses them and names the rasterize command', () => {
    const text = viaCopyPlan('text', true, true)
    assert.ok(text.kind === 'refuse' && text.message.includes('Layer via Cut') && text.message.includes('Rasterize Type'))
    const smart = viaCopyPlan('smart', true, true)
    assert.ok(smart.kind === 'refuse' && smart.message.includes('Rasterize Smart Object'))
    const group = viaCopyPlan('group', true, true)
    assert.ok(group.kind === 'refuse' && group.message.endsWith('the target layer has no pixels.'))
  })
})

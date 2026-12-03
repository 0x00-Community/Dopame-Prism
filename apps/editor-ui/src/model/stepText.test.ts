import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { filterDetails } from './stepText.ts'

describe('filterDetails', () => {
  test('Filter Gallery steps list only the effect controls', () => {
    const lines = filterDetails({ kind: 'rough_pastels', radius: 1, art: { stroke_length: 6, stroke_detail: 4, relief: 20 } })
    assert.deepEqual(lines, ['Stroke Length: 6', 'Stroke Detail: 4', 'Relief: 20'])
  })

  test('filters without a radius do not show the preview placeholder', () => {
    assert.deepEqual(filterDetails({ kind: 'twirl', radius: 1, angle: 50 }), ['Angle: 50'])
    assert.deepEqual(filterDetails({ kind: 'wave', radius: 1, wavelength: 40, amplitude: 10, waveType: 'sine' }), ['Wavelength: 40', 'Amplitude: 10', 'Type: sine'])
    assert.deepEqual(filterDetails({ kind: 'find_edges', radius: 1 }), [])
  })

  test('filters with a radius still show it, and long lists are counted', () => {
    assert.deepEqual(filterDetails({ kind: 'gaussian_blur', radius: 5 }), ['Radius: 5'])
    const kernel = Array.from({ length: 25 }, (_, i) => (i === 12 ? 1 : 0))
    assert.deepEqual(filterDetails({ kind: 'custom', radius: 1, kernel, scale: 1, offset: 0 })[0], `Kernel: ${kernel.join(', ')}`)
    const big = filterDetails({ kind: 'shape_blur', radius: 4, shapeKernel: [] })
    assert.ok(!big.some((l) => l.startsWith('Shape: [object')))
  })
})

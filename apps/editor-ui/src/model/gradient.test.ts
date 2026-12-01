import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { fromGradientSpace, GRADIENT_TABLE, gradientTable, gradientWire, sampleGradient, toGradientSpace, twoStop, type GradientInterpolation } from './gradient.ts'
import { stopsTable } from './layerTree.ts'

const CASES: ReadonlyArray<readonly [readonly [number, number, number], readonly [number, number, number], GradientInterpolation, readonly [number, number, number]]> = [
  [[0, 0, 0], [255, 255, 255], 'classic', [0.5001, 0.5001, 0.5001]],
  [[0, 0, 0], [255, 255, 255], 'linear', [0.7354, 0.7354, 0.7354]],
  [[0, 0, 0], [255, 255, 255], 'perceptual', [0.3887, 0.3887, 0.3887]],
  [[255, 0, 0], [0, 0, 255], 'linear', [0.7353, 0, 0.7354]],
  [[255, 0, 0], [0, 0, 255], 'perceptual', [0.5503, 0.3256, 0.6366]],
  [[255, 255, 0], [0, 0, 255], 'perceptual', [0.4224, 0.6723, 0.7806]],
]

describe('gradient interpolation methods', () => {
  test('table entry 2048 matches the reference values the C++ golden test uses', () => {
    for (const [a, b, method, expect] of CASES) {
      const table = gradientTable(twoStop([...a, 255], [...b, 128]), method)
      assert.equal(table.length, GRADIENT_TABLE * 4)
      for (let c = 0; c < 3; c++) assert.ok(Math.abs(table[2048 * 4 + c]! - expect[c]!) < 2e-3, `${method} ${a} ${b} channel ${c}`)
      assert.ok(Math.abs(table[2048 * 4 + 3]! - (1 + 128 / 255) / 2) < 1e-3)
      for (let c = 0; c < 3; c++) {
        assert.ok(Math.abs(table[c]! - a[c]! / 255) < 1e-4)
        assert.ok(Math.abs(table[(GRADIENT_TABLE - 1) * 4 + c]! - b[c]! / 255) < 1e-4)
      }
    }
  })

  test('colour space conversions round trip', () => {
    for (const method of ['linear', 'perceptual'] as const) {
      for (let v = 0; v < 256; v += 5) {
        const rgb = [v / 255, (255 - v) / 255, 0.25]
        const back = fromGradientSpace(method, toGradientSpace(method, rgb))
        for (let c = 0; c < 3; c++) assert.ok(Math.abs(back[c]! - rgb[c]!) < 2e-4)
      }
    }
  })

  test('classic tables equal the old per-entry sampling', () => {
    const g = twoStop([10, 200, 30, 255], [250, 5, 90, 64])
    const table = gradientTable(g, 'classic')
    const c = sampleGradient(g, 1000 / (GRADIENT_TABLE - 1))
    assert.deepEqual(table.slice(4000, 4004), [c[0] / 255, c[1] / 255, c[2] / 255, c[3] / 255])
  })

  test('the wire carries the method only when it is not classic', () => {
    const def = { name: 'x', colors: [{ at: 0, mid: 0.5, color: 'fg' as const }, { at: 1, mid: 0.5, color: 'bg' as const }], opacities: [{ at: 0, mid: 0.5, opacity: 1 }, { at: 1, mid: 0.5, opacity: 1 }] }
    assert.equal('interpolation' in gradientWire(def, false, [0, 0, 0], [255, 255, 255]), false)
    assert.equal(gradientWire(def, false, [0, 0, 0], [255, 255, 255], 'perceptual').interpolation, 'perceptual')
  })

  test('two-colour overlays with a method get a table for the GPU', () => {
    const t = stopsTable({ from: [0, 0, 0], to: [255, 255, 255], interpolation: 'linear' })
    assert.ok(Math.abs(t[2048 * 4]! - 0.7354) < 2e-3)
    const p = stopsTable({ from: [0, 0, 0], to: [255, 255, 255], interpolation: 'perceptual' })
    assert.ok(Math.abs(p[2048 * 4]! - 0.3887) < 2e-3)
  })
})

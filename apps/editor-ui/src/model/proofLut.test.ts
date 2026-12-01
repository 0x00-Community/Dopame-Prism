import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { GAMUT_GREY, lutFromWire, type ProofLut, proofPixels, sampleProofLut } from './proofLut.ts'

function lutOf(size: number, f: (r: number, g: number, b: number) => [number, number, number, number]): ProofLut {
  const nodes = new Float32Array(size * size * size * 4)
  for (let b = 0; b < size; b++) {
    for (let g = 0; g < size; g++) {
      for (let r = 0; r < size; r++) nodes.set(f(r / (size - 1), g / (size - 1), b / (size - 1)), ((b * size + g) * size + r) * 4)
    }
  }
  return { size, nodes, outOfGamut: 0 }
}

describe('proof lut', () => {
  test('tetrahedral sampling reproduces any affine map exactly', () => {
    const lut = lutOf(5, (r, g, b) => [0.2 * r + 0.5 * g + 0.1 * b, 1 - r, 0.3 + 0.4 * b - 0.1 * g, r * 0.5])
    for (const [r, g, b] of [[0.1, 0.7, 0.33], [0.9, 0.2, 0.5], [0.5, 0.5, 0.95], [0, 1, 1], [0.61, 0.62, 0.6]] as const) {
      const o = sampleProofLut(lut, r, g, b)
      assert.ok(Math.abs(o[0] - (0.2 * r + 0.5 * g + 0.1 * b)) < 1e-6)
      assert.ok(Math.abs(o[1] - (1 - r)) < 1e-6)
      assert.ok(Math.abs(o[2] - (0.3 + 0.4 * b - 0.1 * g)) < 1e-6)
      assert.ok(Math.abs(o[3] - r * 0.5) < 1e-6)
    }
  })

  test('the wire form is little-endian u16 rgba per node', () => {
    const bytes = new Uint8Array(2 * 2 * 2 * 4 * 2)
    new DataView(bytes.buffer).setUint16(2, 65535, true)
    const lut = lutFromWire(bytes, 2, 1)
    assert.equal(lut.nodes[1], 1)
    assert.equal(lut.nodes[0], 0)
    assert.throws(() => lutFromWire(new Uint8Array(4), 2))
  })

  test('pixels are mapped and out-of-gamut nodes turn grey with the warning on', () => {
    const lut = lutOf(3, (r, g, b) => [1 - r, g, b, g > 0.9 ? 1 : 0])
    const px = new Uint8ClampedArray([0, 0, 255, 255, 10, 255, 20, 128])
    proofPixels(px, lut, false)
    assert.deepEqual([...px], [255, 0, 255, 255, 245, 255, 20, 128])
    const warn = new Uint8ClampedArray([0, 0, 255, 255, 10, 255, 20, 128])
    proofPixels(warn, lut, true)
    assert.deepEqual([...warn], [255, 0, 255, 255, GAMUT_GREY, GAMUT_GREY, GAMUT_GREY, 128])
  })
})

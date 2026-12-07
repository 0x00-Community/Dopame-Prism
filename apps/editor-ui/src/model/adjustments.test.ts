import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { adjustArgs, adjustmentOf, adjustTable, autoClip, curvesTable, HUE_RANGE_DEFAULTS, HUE_RANGES, hueRangesActive, hueRangeWeight, levelsParams, levelsRecord, levelsTable } from './adjustments.ts'
import type { Adjustment, LayerNode } from './types.ts'

const ramp = (f: (v: number) => number) => Array.from({ length: 256 }, (_, v) => f(v))
const quantize = (v: number) => Math.floor(Math.min(1, Math.max(0, v)) * 255 + 0.5)

describe('curves table', () => {
  test('per-channel curves run before the composite curve', () => {
    const adj: Adjustment = { kind: 'curves', params: {}, lut: ramp((v) => Math.min(255, v + 40)), curves: { red: { lut: ramp((v) => 255 - v) }, blue: { lut: ramp((v) => v >> 1) } } }
    const t = curvesTable(adj)
    assert.equal(t.length, 768)
    assert.equal(t[10], 255)
    assert.equal(t[256 + 200], 240)
    assert.equal(t[512 + 100], 90)
    assert.equal(t[100], 195)
  })

  test('the wire form carries one lut per channel and reads back', () => {
    const adj: Adjustment = { kind: 'curves', params: {}, lut: ramp((v) => v), points: [[0, 0], [255, 255]], curves: { green: { lut: ramp((v) => 255 - v), points: [[0, 255], [255, 0]] } } }
    const wire = adjustArgs(adj)
    assert.ok(Array.isArray(wire.lut_green))
    assert.deepEqual(wire.points_green, [[0, 255], [255, 0]])
    assert.equal(wire.lut_red, undefined)
    const back = adjustmentOf({ adjustment: wire } as unknown as LayerNode)!
    assert.deepEqual(back.curves?.green?.lut, adj.curves?.green?.lut)
    assert.equal(back.curves?.red, undefined)
  })
})

describe('levels table', () => {
  test('channel record first, then the composite record', () => {
    const params = levelsParams({ in_black: 0, in_white: 255, gamma: 1, out_black: 0, out_white: 128 }, 'red', { in_black: 50, in_white: 200, gamma: 1, out_black: 0, out_white: 255 })
    const t = levelsTable(params)
    assert.equal(quantize(t[126]!), 65)
    assert.equal(quantize(t[256 + 126]!), 63)
    assert.equal(quantize(t[40]!), 0)
    assert.equal(adjustTable({ kind: 'levels', params })!.length, 768)
  })

  test('the gamma toe and the three roundings match the Worker rule', () => {
    const t = levelsTable({ in_black: 0, in_white: 255, gamma: 1.78, out_black: 0, out_white: 255 })
    const samples: Array<[number, number]> = [[2, 7], [3, 10], [5, 17], [8, 26], [11, 35], [14, 43], [17, 51], [20, 58], [23, 64], [27, 72], [30, 77], [33, 81]]
    for (const [v, want] of samples) assert.equal(Math.round(t[v]! * 255), want)
    const plain = levelsTable({ in_black: 0, in_white: 255, gamma: 1.38, out_black: 0, out_white: 255 })
    assert.equal(Math.round(plain[10]! * 255), Math.floor(255 * Math.pow(10 / 255, 1 / 1.38) + 0.5))
    // the same threshold and values as the Worker's adjust_levels_follow_photoshop_in_the_gamma_toe
    const at145 = levelsTable({ in_black: 0, in_white: 255, gamma: 1.45, out_black: 0, out_white: 255 })
    const at146 = levelsTable({ in_black: 0, in_white: 255, gamma: 1.46, out_black: 0, out_white: 255 })
    assert.deepEqual([1, 3, 10].map((v) => Math.round(at145[v]! * 255)), [6, 12, 27])
    assert.deepEqual([1, 3, 10].map((v) => Math.round(at146[v]! * 255)), [3, 7, 23])
  })

  test('an identity channel record leaves no keys behind', () => {
    const set = levelsParams({}, 'green', { in_black: 10, in_white: 255, gamma: 1, out_black: 0, out_white: 255 })
    assert.equal(set.green_in_black, 10)
    const cleared = levelsParams(set, 'green', { in_black: 0, in_white: 255, gamma: 1, out_black: 0, out_white: 255 })
    assert.equal(Object.keys(cleared).some((k) => k.startsWith('green_')), false)
    assert.deepEqual(levelsRecord(cleared, 'green'), { in_black: 0, in_white: 255, gamma: 1, out_black: 0, out_white: 255 })
  })
})

describe('hue ranges', () => {
  test('weights at the default range bounds match the worker', () => {
    const reds = HUE_RANGE_DEFAULTS.reds
    assert.equal(hueRangeWeight(reds, 315), 0)
    assert.equal(hueRangeWeight(reds, 330), 0.5)
    assert.equal(hueRangeWeight(reds, 0), 1)
    assert.equal(hueRangeWeight(reds, 30), 0.5)
    assert.equal(hueRangeWeight(reds, 45), 0)
    for (let h = 0; h < 360; h += 7.5) {
      const sum = HUE_RANGES.reduce((s, r) => s + hueRangeWeight(HUE_RANGE_DEFAULTS[r], h), 0)
      assert.ok(Math.abs(sum - 1) < 1e-9)
    }
  })

  test('the range table is sent only when a range edits something', () => {
    assert.equal(hueRangesActive({ hue: 30 }), false)
    assert.equal(adjustTable({ kind: 'hue_saturation', params: { hue: 30 } }), null)
    const t = adjustTable({ kind: 'hue_saturation', params: { blues_lightness: 40, cyans_from: 140 } })!
    assert.equal(t.length, 42)
    assert.deepEqual(t.slice(21, 25), [140, 25, 55, 85])
    assert.equal(t[4 * 7 + 6], 0.4)
    assert.equal(hueRangesActive({ blues_lightness: 40, colorize: 1 }), false)
  })
})

describe('black & white tint and auto', () => {
  test('tint colour goes through the table', () => {
    assert.equal(adjustTable({ kind: 'black_white', params: {} }), null)
    assert.deepEqual(adjustTable({ kind: 'black_white', params: { tint: 1, tint_r: 255, tint_g: 0, tint_b: 51 } }), [1, 0, 0.2])
  })

  test('auto clips 0.1% at each end like adjust.auto', () => {
    const h = new Uint32Array(256)
    h[10] = 1
    h[20] = 5000
    h[200] = 5000
    h[250] = 1
    assert.deepEqual(autoClip(h), [20, 200])
    assert.deepEqual(autoClip(new Uint32Array(256)), [0, 255])
  })
})

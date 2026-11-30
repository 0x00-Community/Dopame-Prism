import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { blendIfDefault, blendIfGray, dragHandle, formatRange, packBlendIf, rangeWeight, withRange } from './blendIf.ts'
import { displayProgram } from './layerTree.ts'
import type { LayerNode } from './types.ts'

function node(id: string, patch: Partial<LayerNode> = {}): LayerNode {
  return { id, kind: 'raster', parent_id: null, name: id, visible: true, opacity: 1, blend_mode: 'normal', generation: 1, bounds: { x: 0, y: 0, w: 10, h: 10 }, ...patch }
}

describe('blend if', () => {
  test('weights match the worker on 8-bit levels', () => {
    assert.equal(rangeWeight([10, 19, 255, 255], 9), 0)
    assert.equal(rangeWeight([10, 19, 255, 255], 10), 0.1)
    assert.equal(rangeWeight([10, 19, 255, 255], 14), 0.5)
    assert.equal(rangeWeight([0, 0, 140, 160], 152), 9 / 21)
    assert.equal(rangeWeight([50, 50, 200, 200], 201), 0)
    assert.equal(blendIfGray(0, 0, 250), 27)
    assert.equal(blendIfGray(0, 0, 251), 28)
    assert.equal(blendIfGray(120, 129, 149), 128)
  })

  test('dragging a joined handle moves both halves; alt splits it', () => {
    assert.deepEqual(dragHandle([0, 0, 255, 255], 'black-lo', 40, false), [40, 40, 255, 255])
    assert.deepEqual(dragHandle([40, 40, 255, 255], 'black-hi', 70, true), [40, 70, 255, 255])
    assert.deepEqual(dragHandle([40, 70, 255, 255], 'black-lo', 90, false), [70, 70, 255, 255])
    assert.deepEqual(dragHandle([0, 0, 255, 255], 'white-hi', 180, false), [0, 0, 180, 180])
    assert.deepEqual(dragHandle([0, 0, 180, 180], 'white-lo', 150, true), [0, 0, 150, 180])
    assert.deepEqual(dragHandle([0, 100, 150, 180], 'white-lo', 20, false), [0, 100, 100, 180])
    assert.equal(formatRange(40, 70), '40 / 70')
    assert.equal(formatRange(255, 255), '255')
  })

  test('only non-default ranges are kept and packed in display order', () => {
    const bi = withRange(null, 'red', 'under', [0, 0, 128, 200])
    assert.deepEqual(bi, { red: { under: [0, 0, 128, 200] } })
    assert.equal(withRange(bi, 'red', 'under', [0, 0, 255, 255]), null)
    assert.ok(blendIfDefault(null))
    const packed = packBlendIf(bi)
    assert.equal(packed?.length, 8)
    assert.equal(packed?.[0], 0xffff0000)
    assert.equal(packed?.[5], (128 << 16 | 200 << 24) >>> 0)
    assert.equal(packBlendIf(null), undefined)
  })

  test('display program carries blend if on layers, groups and the clip end of a base', () => {
    const bi = { gray: { under: [10, 20, 255, 255] as const } }
    const prog = displayProgram([node('a', { blend_if: bi }), node('b', { blend_if: bi }), node('c', { clipped: true })])
    const a = prog.find((m) => m.id === 'a')
    const b = prog.find((m) => m.id === 'b')
    const end = prog.find((m) => m.id === 'b#clipend')
    assert.ok(a?.blendIf)
    assert.equal(b?.blendIf, undefined)
    assert.deepEqual(end?.blendIf, a?.blendIf)
    const g = displayProgram([node('x', { parent_id: 'g' }), node('g', { kind: 'group', blend_mode: 'pass-through', blend_if: bi })])
    assert.ok(g.find((m) => m.id === 'g' && m.op === 'end')?.blendIf)
  })
})

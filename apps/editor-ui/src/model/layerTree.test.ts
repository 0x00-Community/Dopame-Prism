import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { displayProgram, effectId, planDrop, programDepth, treeRows } from './layerTree.ts'
import { BLEND_INDEX, type LayerNode } from './types.ts'

function node(id: string, patch: Partial<LayerNode> = {}): LayerNode {
  return { id, kind: 'raster', parent_id: null, name: id, visible: true, opacity: 1, blend_mode: 'normal', generation: 1, bounds: { x: 0, y: 0, w: 10, h: 10 }, ...patch }
}

const group = (id: string, patch: Partial<LayerNode> = {}): LayerNode => node(id, { kind: 'group', blend_mode: 'pass-through', ...patch })

const NONE: ReadonlySet<string> = new Set()

describe('treeRows', () => {
  const nodes = [node('bg'), node('a', { parent_id: 'G' }), node('b', { parent_id: 'G' }), group('G'), node('top')]

  test('lists top first with depth and child counts', () => {
    const rows = treeRows(nodes, NONE)
    assert.deepEqual(
      rows.map((r) => [r.node.id, r.depth, r.children]),
      [['top', 0, 0], ['G', 0, 2], ['b', 1, 0], ['a', 1, 0], ['bg', 0, 0]],
    )
  })

  test('hides the contents of a collapsed group', () => {
    assert.deepEqual(treeRows(nodes, new Set(['G'])).map((r) => r.node.id), ['top', 'G', 'bg'])
  })
})

describe('planDrop', () => {
  const nodes = [node('bg'), node('a', { parent_id: 'G' }), group('G'), node('x'), node('top')]
  const rows = treeRows(nodes, NONE)
  const row = (id: string) => rows.find((r) => r.node.id === id)!

  test('dropping into a group appends at the top of its children', () => {
    assert.deepEqual(planDrop(nodes, 'x', row('G'), 'into', NONE), { parent: 'G', index: 1 })
  })

  test('dropping below an expanded group goes inside it, below a collapsed one beside it', () => {
    assert.deepEqual(planDrop(nodes, 'top', row('G'), 'below', NONE), { parent: 'G', index: 1 })
    assert.deepEqual(planDrop(nodes, 'top', row('G'), 'below', new Set(['G'])), { parent: null, index: 1 })
  })

  test('dropping above and below a sibling', () => {
    assert.deepEqual(planDrop(nodes, 'top', row('bg'), 'above', NONE), { parent: null, index: 1 })
    assert.deepEqual(planDrop(nodes, 'x', row('bg'), 'below', NONE), { parent: null, index: 0 })
  })

  test('a drop onto itself, into its own subtree or onto its current place is refused', () => {
    assert.equal(planDrop(nodes, 'G', row('G'), 'into', NONE), null)
    assert.equal(planDrop(nodes, 'G', row('a'), 'above', NONE), null)
    assert.equal(planDrop(nodes, 'x', row('top'), 'below', NONE), null)
    assert.equal(planDrop(nodes, 'missing', row('bg'), 'above', NONE), null)
  })
})

describe('displayProgram', () => {
  test('plain layers come out bottom to top with their opacity, fill and blend index', () => {
    const program = displayProgram([node('bg'), node('a', { opacity: 0.5, fill: 0.5, blend_mode: 'multiply' })])
    assert.deepEqual(program.map((m) => m.id), ['bg', 'a'])
    assert.equal(program[1]!.opacity, 0.25)
    assert.equal(program[1]!.mode, BLEND_INDEX.multiply)
    assert.equal(programDepth(program), 0)
  })

  test('the special eight keep fill apart from opacity; other modes fold it in', () => {
    const program = displayProgram([node('bg'), node('a', { opacity: 0.8, fill: 0.5, blend_mode: 'linear-dodge' }), node('b', { opacity: 0.8, fill: 0.5, blend_mode: 'hue' })])
    assert.equal(program[1]!.opacity, 0.8)
    assert.equal(program[1]!.fill, 0.5)
    assert.equal(program[1]!.mode, BLEND_INDEX['linear-dodge'])
    assert.ok(Math.abs(program[2]!.opacity - 0.4) < 1e-12)
    assert.equal(program[2]!.fill, undefined)
    assert.equal(program[2]!.mode, BLEND_INDEX.hue)
  })

  test('a group brackets its contents with begin and end; pass-through is not isolated', () => {
    const program = displayProgram([node('bg'), node('a', { parent_id: 'G' }), group('G', { opacity: 0.8 })])
    assert.deepEqual(program.map((m) => [m.id, m.op ?? 'layer']), [['bg', 'layer'], ['G#begin', 'begin'], ['a', 'layer'], ['G', 'end']])
    assert.equal(program[3]!.isolated, false)
    assert.equal(program[3]!.opacity, 0.8)
    assert.equal(programDepth(program), 1)
  })

  test('nested groups nest the brackets and a blend mode isolates the group', () => {
    const nodes = [node('a', { parent_id: 'inner' }), group('inner', { parent_id: 'outer', blend_mode: 'screen' }), group('outer')]
    const program = displayProgram(nodes)
    assert.deepEqual(program.map((m) => m.id), ['outer#begin', 'inner#begin', 'a', 'inner', 'outer'])
    assert.equal(program[3]!.isolated, true)
    assert.equal(programDepth(program), 2)
  })

  test('hidden layers and the contents of hidden groups are left out', () => {
    const program = displayProgram([node('bg'), node('a', { parent_id: 'G' }), group('G', { visible: false }), node('h', { visible: false })])
    assert.deepEqual(program.map((m) => m.id), ['bg'])
  })

  test('clipped layers draw atop their base inside a clip bracket', () => {
    const program = displayProgram([node('base', { opacity: 0.6 }), node('clip', { clipped: true })])
    assert.deepEqual(program.map((m) => [m.id, m.op ?? 'layer']), [['base#clip', 'begin'], ['base', 'layer'], ['clip', 'layer'], ['base#clipend', 'end']])
    assert.equal(program[1]!.opacity, 1)
    assert.equal(program[2]!.atop, true)
    assert.equal(program[3]!.opacity, 0.6)
    assert.equal(programDepth(program), 1)
  })

  test('layer style effects get their own entries around the layer', () => {
    const style = {
      enabled: true,
      drop_shadow: { enabled: true, opacity: 0.5, mode: 'multiply' },
      color_overlay: { enabled: false },
      stroke: { enabled: true, opacity: 1, mode: 'normal' },
    } as unknown as LayerNode['style']
    const program = displayProgram([node('a', { style })])
    assert.deepEqual(program.map((m) => m.id), [effectId('a', 'shadow'), 'a', effectId('a', 'stroke')])
  })
})

describe('programDepth', () => {
  test('counts the deepest begin nesting and ignores unmatched ends', () => {
    assert.equal(programDepth([]), 0)
    assert.equal(programDepth([{ op: 'end' }, { op: 'begin' }, { op: 'begin' }, { op: 'end' }, { op: 'begin' }, { op: 'end' }, { op: 'end' }]), 2)
  })
})

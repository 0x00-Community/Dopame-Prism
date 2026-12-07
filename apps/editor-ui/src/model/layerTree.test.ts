import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { arrangeStep, displayProgram, effectId, insertSlot, nextActive, planDrop, programDepth, toggleLayerSelection, treeRows, typeLayerAt } from './layerTree.ts'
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

  test('the fill opacity of a group scales its contents at the end bracket', () => {
    const program = displayProgram([node('bg'), node('a', { parent_id: 'G' }), group('G', { opacity: 0.8, fill: 0.5, blend_mode: 'normal' })])
    assert.equal(program[3]!.opacity, 0.4)
    assert.equal(program[3]!.isolated, true)
  })

  test('nested groups nest the brackets and a blend mode isolates the group', () => {
    const nodes = [node('a', { parent_id: 'inner' }), group('inner', { parent_id: 'outer', blend_mode: 'screen' }), group('outer')]
    const program = displayProgram(nodes)
    assert.deepEqual(program.map((m) => m.id), ['outer#begin', 'inner#begin', 'a', 'inner', 'outer'])
    assert.equal(program[3]!.isolated, true)
    assert.equal(programDepth(program), 2)
  })

  test('a knockout layer is drawn isolated and its end knocks out to its parent or the Background', () => {
    const nodes = [node('bg', { background: true }), node('red'), node('green', { parent_id: 'G' }), node('blue', { parent_id: 'G', knockout: 'shallow', opacity: 0.7, fill: 0.5, blend_mode: 'multiply' }), group('G')]
    const program = displayProgram(nodes)
    assert.deepEqual(program.map((m) => [m.id, m.op ?? 'layer']), [['bg', 'layer'], ['red', 'layer'], ['G#begin', 'begin'], ['G#mark', 'mark'], ['green', 'layer'], ['blue#knockout', 'begin'], ['blue', 'layer'], ['blue#knockend', 'end'], ['G', 'end']])
    const inner = program[6]!
    assert.deepEqual([inner.opacity, inner.fill, inner.mode], [1, undefined, 0])
    const end = program[7]!
    assert.deepEqual([end.knockout, end.mark, end.opacity, end.fill, end.mode, end.isolated], [true, 0, 0.7, 0.5, BLEND_INDEX.multiply, true])
    // Deep with no isolated ancestor knocks out to the Background, marked right after it.
    const deep = displayProgram(nodes.map((n) => (n.id === 'blue' ? { ...n, knockout: 'deep' as const } : n)))
    assert.deepEqual(deep.slice(0, 3).map((m) => [m.id, m.op ?? 'layer', m.mark]), [['bg', 'layer', undefined], ['bg#mark', 'mark', 0], ['red', 'layer', undefined]])
    assert.equal(deep.find((m) => m.knockout)!.mark, 0)
    // Without a Background, or inside an isolated group, the target is transparent and no mark is written.
    const clear = displayProgram(nodes.map((n) => (n.id === 'bg' ? { ...n, background: false } : n.id === 'blue' ? { ...n, knockout: 'deep' as const } : n)))
    assert.equal(clear.some((m) => m.op === 'mark'), false)
    assert.equal(clear.find((m) => m.knockout)!.mark, -1)
    const isolated = displayProgram(nodes.map((n) => (n.id === 'G' ? { ...n, blend_mode: 'normal' as const } : n)))
    assert.equal(isolated.some((m) => m.op === 'mark'), false)
    assert.equal(isolated.find((m) => m.knockout)!.mark, -1)
  })

  test('a knockout group is isolated; clipped layers and adjustment layers keep no knockout', () => {
    const program = displayProgram([node('bg'), node('a', { parent_id: 'G' }), group('G', { knockout: 'deep', fill: 0.5 })])
    assert.equal(program[1]!.isolated, true)
    const end = program[3]!
    assert.deepEqual([end.id, end.knockout, end.mark, end.fill, end.opacity, end.mode], ['G', true, -1, 0.5, 1, 0])
    const clipped = displayProgram([node('bg'), node('c', { clipped: true, knockout: 'deep' }), node('adj', { kind: 'adjustment', knockout: 'deep', adjustment: { kind: 'invert' } })])
    assert.equal(clipped.some((m) => m.knockout || m.op === 'mark'), false)
  })

  test('nothing inside a pass-through clipping base knocks out, however deep', () => {
    // P is a pass-through group with a clipped layer above it; inside it an isolated group holds a deep knockout.
    const nodes = [node('bg'), node('red', { parent_id: 'I' }), node('blue', { parent_id: 'I', knockout: 'deep' }), group('I', { parent_id: 'P', blend_mode: 'normal' }), group('P'), node('clip', { clipped: true })]
    assert.equal(displayProgram(nodes).some((m) => m.knockout || m.op === 'mark'), false)
    // Without the clipped layer P is an ordinary pass-through group and the deep knockout works.
    assert.equal(displayProgram(nodes.slice(0, 5)).some((m) => m.knockout), true)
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

  test('an adjustment layer as clip base recolours a copy of the backdrop and carries its mask to the end', () => {
    const mask = { enabled: true, default: 255, generation: 1 }
    const base = node('adj', { kind: 'adjustment', opacity: 0.5, blend_mode: 'multiply', adjustment: { kind: 'invert' }, mask, display_mask: mask } as Partial<LayerNode>)
    const program = displayProgram([node('bg'), base, node('clip', { clipped: true })])
    assert.deepEqual(program.map((m) => [m.id, m.op ?? 'layer']), [['bg', 'layer'], ['adj#clip', 'begin'], ['adj', 'adjust'], ['clip', 'layer'], ['adj', 'end']])
    assert.equal(program[1]!.isolated, false)
    assert.equal(program[2]!.mask, 0)
    assert.equal(program[2]!.opacity, 1)
    assert.equal(program[3]!.atop, true)
    assert.deepEqual([program[4]!.keepAlpha, program[4]!.mask, program[4]!.opacity, program[4]!.mode], [true, 1, 0.5, BLEND_INDEX.multiply])
  })

  test('a clipped group is isolated and lands atop its base; hiding the base hides its contents', () => {
    const nodes = [node('base'), node('a', { parent_id: 'G' }), group('G', { clipped: true })]
    const program = displayProgram(nodes)
    assert.deepEqual(program.map((m) => [m.id, m.op ?? 'layer']), [['base#clip', 'begin'], ['base', 'layer'], ['G#begin', 'begin'], ['a', 'layer'], ['G', 'end'], ['base#clipend', 'end']])
    assert.equal(program[2]!.isolated, true)
    assert.equal(program[4]!.atop, true)
    assert.deepEqual(displayProgram([node('base', { visible: false }), ...nodes.slice(1)]).map((m) => m.id), [])
  })

  test('a pass-through group as clip base draws its contents twice and separates its own colour from the backdrop', () => {
    const mask = { enabled: true, default: 255, generation: 1 }
    const nodes = [node('bg'), node('a', { parent_id: 'G', blend_mode: 'multiply' }), group('G', { fill: 0.5, mask, display_mask: mask } as Partial<LayerNode>), node('clip', { clipped: true })]
    const program = displayProgram(nodes)
    assert.deepEqual(program.map((m) => [m.id, m.op ?? 'layer']), [['bg', 'layer'], ['G#clip', 'begin'], ['a', 'layer'], ['G#alpha', 'begin'], ['a', 'layer'], ['G', 'end'], ['clip', 'layer'], ['G#clipend', 'end']])
    assert.equal(program[1]!.isolated, false)
    assert.equal(program[3]!.isolated, true)
    assert.equal(program[2]!.shadow, undefined)
    assert.equal(program[4]!.shadow, true)
    assert.deepEqual([program[5]!.uncomposite, program[5]!.opacity, program[5]!.mask], [true, 0.5, 1])
    assert.equal(program[6]!.atop, true)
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

describe('nextActive', () => {
  const before = [node('bg'), node('l1'), node('l2'), node('l3')]

  test('Merge Down leaves the lower layer active, not the top of the stack', () => {
    assert.equal(nextActive(before, new Set(['bg', 'l1', 'l3']), 'l2'), 'l1')
  })

  test('a second Merge Down then merges the merged layer with the one below it', () => {
    const after = [node('bg'), node('l1'), node('l3')]
    assert.equal(nextActive(after, new Set(['bg', 'l3']), 'l1'), 'bg')
  })

  test('deleting a group skips its children and picks the layer below the group', () => {
    const nodes = [node('bg'), node('a', { parent_id: 'G' }), group('G'), node('top')]
    assert.equal(nextActive(nodes, new Set(['bg', 'top']), 'G'), 'bg')
  })

  test('falls back upwards when nothing is below, and to null when nothing is left', () => {
    assert.equal(nextActive(before, new Set(['l2']), 'bg'), 'l2')
    assert.equal(nextActive(before, new Set(), 'l2'), null)
    assert.equal(nextActive(before, new Set(['bg']), 'gone'), null)
  })
})

describe('insertSlot', () => {
  const nodes = [node('bg'), node('a', { parent_id: 'G' }), group('G'), group('E'), node('top')]

  test('a new layer goes directly above the active layer, in its parent', () => {
    assert.deepEqual(insertSlot(nodes, 'bg'), { index: 1 })
    assert.deepEqual(insertSlot(nodes, 'a'), { index: 2 })
    assert.deepEqual(insertSlot(nodes, 'top'), { index: 5 })
  })

  test('with a group active it goes inside the group, at the top of its children', () => {
    assert.deepEqual(insertSlot(nodes, 'G'), { index: 2, parent: 'G' })
    assert.deepEqual(insertSlot(nodes, 'E'), { index: 3, parent: 'E' })
  })

  test('with nothing active it goes on top', () => {
    assert.deepEqual(insertSlot(nodes, ''), { index: 5 })
  })
})

describe('arrangeStep', () => {
  const nodes = [node('bg'), node('a', { parent_id: 'G' }), node('b', { parent_id: 'G' }), group('G'), node('x'), node('y')]

  test('Send Backward from above a group steps into it as its top child', () => {
    assert.deepEqual(arrangeStep(nodes, 'x', 'backward', 1), { parent: 'G', index: 2 })
  })

  test('Send Backward from the bottom child steps out to just below the group', () => {
    assert.deepEqual(arrangeStep(nodes, 'a', 'backward', 1), { parent: null, index: 1 })
  })

  test('Bring Forward from the top child steps out to just above the group', () => {
    assert.deepEqual(arrangeStep(nodes, 'b', 'forward', 1), { parent: null, index: 2 })
  })

  test('Bring Forward from below a group steps into it as its bottom child', () => {
    const below = [node('bg'), node('z'), node('a', { parent_id: 'G' }), group('G')]
    assert.deepEqual(arrangeStep(below, 'z', 'forward', 1), { parent: 'G', index: 0 })
  })

  test('plain siblings swap one slot; the Background floor and the top stop it', () => {
    assert.deepEqual(arrangeStep(nodes, 'x', 'forward', 1), { parent: null, index: 3 })
    assert.deepEqual(arrangeStep(nodes, 'a', 'forward', 1), { parent: 'G', index: 1 })
    assert.equal(arrangeStep(nodes, 'y', 'forward', 1), null)
    assert.equal(arrangeStep([node('bg'), node('x')], 'x', 'backward', 1), null)
  })

  test('an artboard does not step into a group', () => {
    const boards = [node('k'), group('G'), group('B', { artboard: { rect: { x: 0, y: 0, w: 5, h: 5 }, background: 'white', color: [255, 255, 255] } as LayerNode['artboard'] })]
    assert.deepEqual(arrangeStep(boards, 'B', 'backward'), { parent: null, index: 1 })
  })
})

describe('typeLayerAt', () => {
  const spec = { content: 't', font: 'Helvetica', size: 10, color: [0, 0, 0], x: 0, y: 0, align: 'left', leading: 12, antialias: true } as unknown as NonNullable<LayerNode['text']>
  const box = (n: LayerNode) => (n.text ? { x: 0, y: 0, w: n.id === 'big' ? 100 : 10, h: n.id === 'big' ? 100 : 10 } : null)

  test('ignores pixel layers whose bounds cover the point and picks the type layer by its text bounds', () => {
    const nodes = [node('bg'), node('t', { kind: 'text', text: spec }), node('px', { bounds: { x: 0, y: 0, w: 100, h: 100 } })]
    assert.equal(typeLayerAt(nodes, 5, 5, box)?.id, 't')
  })

  test('skips hidden type layers and type layers inside hidden groups', () => {
    const nodes = [
      node('t', { kind: 'text', text: spec }),
      node('h', { kind: 'text', text: spec, visible: false }),
      node('in', { kind: 'text', text: spec, parent_id: 'G' }),
      group('G', { visible: false }),
    ]
    assert.equal(typeLayerAt(nodes, 5, 5, box)?.id, 't')
  })

  test('misses outside every text box', () => {
    const nodes = [node('t', { kind: 'text', text: spec }), node('big', { kind: 'text', text: spec, bounds: { x: 0, y: 0, w: 100, h: 100 } })]
    assert.equal(typeLayerAt(nodes, 50, 50, box)?.id, 'big')
    assert.equal(typeLayerAt(nodes, 150, 5, box), null)
  })
})

describe('toggleLayerSelection (Cmd-click outside the thumbnail)', () => {
  test('adds an unselected layer and makes it active', () => {
    assert.deepEqual(toggleLayerSelection(['a'], 'a', 'b'), { ids: ['a', 'b'], active: 'b' })
  })
  test('removes a selected layer; removing the active one activates the last remaining', () => {
    assert.deepEqual(toggleLayerSelection(['a', 'b', 'c'], 'c', 'c'), { ids: ['a', 'b'], active: 'b' })
    assert.deepEqual(toggleLayerSelection(['a', 'b', 'c'], 'c', 'a'), { ids: ['b', 'c'], active: 'c' })
  })
  test('the only selected layer stays selected (no empty layer selection)', () => {
    assert.equal(toggleLayerSelection(['a'], 'a', 'a'), null)
  })
})

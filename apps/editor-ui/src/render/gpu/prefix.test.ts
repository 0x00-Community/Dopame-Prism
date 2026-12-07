import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { LayerDisplayMeta } from '../../model/display.ts'
import { firstChange, ownerOf, prefixCut } from './prefix.ts'

const layer = (id: string, extra: Partial<LayerDisplayMeta> = {}): LayerDisplayMeta => ({ id, visible: true, opacity: 1, mode: 0, mask: 0, maskValue: 255, ...extra })
const begin = (id: string, isolated = true): LayerDisplayMeta => layer(`${id}#begin`, { op: 'begin', isolated })
const end = (id: string): LayerDisplayMeta => layer(id, { op: 'end', isolated: true })

describe('prefixCut', () => {
  const flat = ['a', 'b', 'c', 'd', 'e'].map((id) => layer(id))

  test('a top-level layer cuts right below itself', () => {
    assert.equal(prefixCut(flat, 'e'), 4)
    assert.equal(prefixCut(flat, 'c'), 2)
    assert.equal(prefixCut(flat, 'a'), 0)
  })

  test('a knockout mark is never inside the prefix: the cut stops at the first mark', () => {
    const order = [layer('bg'), layer('bg#mark', { op: 'mark', mark: 0 }), layer('red'), layer('blue#knockout', { op: 'begin', isolated: true }), layer('blue'), layer('blue#knockend', { op: 'end', knockout: true, mark: 0 })]
    assert.equal(prefixCut(order, 'blue'), 1)
    assert.equal(prefixCut(order, 'red'), 1)
    assert.equal(prefixCut(order, 'bg'), 0)
    const inGroup = [layer('bg'), begin('G', false), layer('G#mark', { op: 'mark', mark: 0 }), layer('x'), end('G'), layer('top')]
    assert.equal(prefixCut(inGroup, 'top'), 1)
  })

  test('no active layer or an unknown one gives no prefix', () => {
    assert.equal(prefixCut(flat, null), 0)
    assert.equal(prefixCut(flat, 'zz'), 0)
  })

  test('a layer on an artboard cuts below the artboard, which is a top-level unit', () => {
    const order = [layer('loose'), begin('A', false), layer('a1'), layer('a2'), end('A'), begin('B', false), layer('b1'), end('B')]
    assert.equal(prefixCut(order, 'a2'), 1)
    assert.equal(prefixCut(order, 'b1'), 5)
    assert.equal(prefixCut(order, 'B'), 5)
  })

  test('a layer inside a group cuts below the top-level group', () => {
    const order = [layer('a'), layer('b'), begin('g'), layer('c'), begin('h', false), layer('d'), end('h'), end('g'), layer('e')]
    assert.equal(prefixCut(order, 'd'), 2)
    assert.equal(prefixCut(order, 'c'), 2)
    assert.equal(prefixCut(order, 'h'), 2)
    assert.equal(prefixCut(order, 'g'), 2)
    assert.equal(prefixCut(order, 'e'), 8)
  })

  test('a clipped layer and its base cut below the clipping unit', () => {
    const order = [layer('a'), layer('b'), layer('base#clip', { op: 'begin', isolated: true }), layer('base'), layer('c', { atop: true }), layer('base#clipend', { op: 'end', isolated: true }), layer('top')]
    assert.equal(prefixCut(order, 'c'), 2)
    assert.equal(prefixCut(order, 'base'), 2)
    assert.equal(prefixCut(order, 'top'), 6)
  })

  test('effect pseudo-layers of the active layer stay above the cut', () => {
    const order = [layer('a'), layer('b'), layer('t::shadow'), layer('t::glow'), layer('t'), layer('t::stroke')]
    assert.equal(prefixCut(order, 't'), 2)
  })

  test('the quick mask overlay cuts below itself', () => {
    const order = [layer('a'), layer('b'), layer('::quickmask', { op: 'quickmask' })]
    assert.equal(prefixCut(order, '::quickmask'), 2)
  })

  test('an unbalanced end does not go below depth zero', () => {
    const order = [layer('a'), end('x'), layer('b'), layer('c')]
    assert.equal(prefixCut(order, 'c'), 3)
  })
})

describe('ownerOf', () => {
  test('strips effect, group, clip, ghost and history suffixes', () => {
    assert.equal(ownerOf('L1'), 'L1')
    assert.equal(ownerOf('L1::shadow'), 'L1')
    assert.equal(ownerOf('L1#begin'), 'L1')
    assert.equal(ownerOf('L1#clipend'), 'L1')
    assert.equal(ownerOf('L1@3@0'), 'L1')
    assert.equal(ownerOf('::quickmask'), '::quickmask')
  })
})

describe('firstChange', () => {
  const order = [layer('a'), layer('b'), layer('c')]

  test('identical programs have no change', () => {
    assert.equal(firstChange(order, order.map((m) => ({ ...m }))), -1)
  })

  test('the first differing entry is reported', () => {
    assert.equal(firstChange(order, [layer('a'), layer('b'), layer('c', { opacity: 0.5 })]), 2)
    assert.equal(firstChange(order, [layer('a'), layer('b', { mode: 3 }), layer('c', { opacity: 0.5 })]), 1)
    assert.equal(firstChange(order, [layer('a', { fill: 0.4 }), layer('b'), layer('c')]), 0)
    assert.equal(firstChange(order, [layer('a'), layer('b', { blendIf: [1, 2, 3, 4, 5, 6, 7, 8] }), layer('c')]), 1)
    assert.equal(firstChange(order, [layer('a'), layer('b', { visible: false }), layer('c')]), 1)
    const board = (x: number) => ({ rect: { x, y: 0, w: 10, h: 10 }, fill: [255, 255, 255, 255] as const })
    assert.equal(firstChange([layer('a'), layer('b', { board: board(0) })], [layer('a'), layer('b', { board: board(1) })]), 1)
    assert.equal(firstChange([layer('a'), layer('b', { board: board(0) })], [layer('a'), layer('b', { board: board(0) })]), -1)
  })

  test('a removed or added entry counts from where the lists part', () => {
    assert.equal(firstChange(order, [layer('a'), layer('b')]), 2)
    assert.equal(firstChange(order, [layer('a'), layer('c')]), 1)
    assert.equal(firstChange(order, [...order, layer('d')]), 3)
  })

  test('adjustment parameters and gradient tables count', () => {
    const adj = (v: number): LayerDisplayMeta => layer('adj', { op: 'adjust', adjust: { kind: 'brightness_contrast', params: { brightness: v } } as LayerDisplayMeta['adjust'] })
    assert.equal(firstChange([layer('a'), adj(10)], [layer('a'), adj(20)]), 1)
    const g = { from: [0, 0, 0], to: [1, 1, 1], opacity: 1, fromAlpha: 1, toAlpha: 1, mode: 0, style: 0, reverse: false, line: [1, 0, 0], dir: [1, 0] } as const
    const t1 = [1, 2, 3]
    assert.equal(firstChange([layer('a', { gradient: { ...g, table: t1 } })], [layer('a', { gradient: { ...g, table: t1 } })]), -1)
    assert.equal(firstChange([layer('a', { gradient: { ...g, table: t1 } })], [layer('a', { gradient: { ...g, table: [1, 2, 3] } })]), 0)
  })
})

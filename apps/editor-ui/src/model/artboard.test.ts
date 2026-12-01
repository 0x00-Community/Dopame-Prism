import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { addButtonPoint, artboardFill, artboardOf, artboardRects, besideArtboard, dragRect, hitArtboard, insideBoard, nextArtboardRect, pasteboardRects, resizeArtboard } from './artboard.ts'
import { displayProgram } from './layerTree.ts'
import type { ArtboardWire, LayerNode, Rect } from './types.ts'

function node(id: string, patch: Partial<LayerNode> = {}): LayerNode {
  return { id, kind: 'raster', parent_id: null, name: id, visible: true, opacity: 1, blend_mode: 'normal', generation: 1, bounds: { x: 0, y: 0, w: 10, h: 10 }, ...patch }
}

const board = (id: string, rect: Rect, extra: Partial<ArtboardWire> = {}): LayerNode =>
  node(id, { kind: 'group', blend_mode: 'pass-through', artboard: { rect, background: 'white', color: [255, 255, 255], ...extra } })

const A: Rect = { x: 100, y: 50, w: 200, h: 100 }
const B: Rect = { x: 400, y: 50, w: 100, h: 300 }
const nodes = [node('loose'), node('a1', { parent_id: 'A' }), board('A', A), node('b1', { parent_id: 'B' }), board('B', B, { background: 'custom', color: [10, 20, 30] })]

describe('artboard lookup', () => {
  test('rects in stack order, and none for a plain document', () => {
    assert.deepEqual(artboardRects(nodes), [A, B])
    assert.equal(pasteboardRects([node('x')]), undefined)
    assert.deepEqual(pasteboardRects(nodes, { ids: ['b1', 'B'], dx: 5, dy: -5 }), [A, { ...B, x: 405, y: 45 }])
    assert.deepEqual(pasteboardRects(nodes, null, { id: 'A', rect: { x: 0, y: 0, w: 1, h: 1 } }), [{ x: 0, y: 0, w: 1, h: 1 }, B])
  })

  test('the artboard of a layer is its top-level artboard ancestor', () => {
    assert.equal(artboardOf(nodes, 'a1')?.id, 'A')
    assert.equal(artboardOf(nodes, 'B')?.id, 'B')
    assert.equal(artboardOf(nodes, 'loose'), null)
  })

  test('background fills match the worker', () => {
    assert.deepEqual(artboardFill('white', [1, 2, 3]), [255, 255, 255, 255])
    assert.deepEqual(artboardFill('black', [1, 2, 3]), [0, 0, 0, 255])
    assert.deepEqual(artboardFill('transparent', [1, 2, 3]), [0, 0, 0, 0])
    assert.deepEqual(artboardFill('custom', [1, 2, 3]), [1, 2, 3, 255])
  })
})

describe('hitArtboard', () => {
  test('handles and + buttons only on the selected artboard', () => {
    assert.deepEqual(hitArtboard(nodes, 'A', 100, 50, 4), { kind: 'handle', id: 'A', handle: 'nw' })
    assert.deepEqual(hitArtboard(nodes, 'A', 300, 100, 4), { kind: 'handle', id: 'A', handle: 'e' })
    assert.deepEqual(hitArtboard(nodes, 'A', 200, 150, 4), { kind: 'handle', id: 'A', handle: 's' })
    const [px, py] = addButtonPoint(A, 'right', 12)
    assert.deepEqual(hitArtboard(nodes, 'A', px + 2, py - 2, 4), { kind: 'add', id: 'A', side: 'right' })
    assert.deepEqual(hitArtboard(nodes, 'B', 100, 50, 4), { kind: 'body', id: 'A' })
  })

  test('body, name label and empty pasteboard', () => {
    assert.deepEqual(hitArtboard(nodes, null, 150, 80, 4), { kind: 'body', id: 'A' })
    assert.deepEqual(hitArtboard(nodes, null, 420, 45, 4), { kind: 'label', id: 'B' })
    assert.equal(hitArtboard(nodes, null, 350, 80, 4), null)
    assert.equal(hitArtboard(nodes, null, 150, 30, 4), null)
  })
})

describe('artboard geometry', () => {
  test('resizing from each kind of handle keeps the opposite edges', () => {
    assert.deepEqual(resizeArtboard(A, 'e', 30, 99), { x: 100, y: 50, w: 230, h: 100 })
    assert.deepEqual(resizeArtboard(A, 'nw', -10, 20), { x: 90, y: 70, w: 210, h: 80 })
    assert.deepEqual(resizeArtboard(A, 'w', 500, 0), { x: 299, y: 50, w: 1, h: 100 })
    assert.deepEqual(resizeArtboard(A, 'se', 200, 10, true), { x: 100, y: 50, w: 400, h: 200 })
  })

  test('drag rectangles are normalised and at least one pixel', () => {
    assert.deepEqual(dragRect(30.4, 20, 10, 5.6), { x: 10, y: 6, w: 20, h: 14 })
    assert.deepEqual(dragRect(5, 5, 5, 5), { x: 5, y: 5, w: 1, h: 1 })
  })

  test('+ buttons add a same-size artboard one gap away', () => {
    assert.deepEqual(besideArtboard(A, 'right', 100), { x: 400, y: 50, w: 200, h: 100 })
    assert.deepEqual(besideArtboard(A, 'left', 100), { x: -200, y: 50, w: 200, h: 100 })
    assert.deepEqual(besideArtboard(A, 'bottom', 100), { x: 100, y: 250, w: 200, h: 100 })
    assert.deepEqual(besideArtboard(A, 'top', 100), { x: 100, y: -150, w: 200, h: 100 })
    assert.deepEqual(besideArtboard(A, 'right', 100, [A, B]), { x: 600, y: 50, w: 200, h: 100 })
    assert.deepEqual(besideArtboard(A, 'right', 100, [A, B, { x: 650, y: 60, w: 10, h: 10 }]), { x: 760, y: 50, w: 200, h: 100 })
  })

  test('a new artboard goes right of the rightmost one', () => {
    assert.deepEqual(nextArtboardRect(nodes, 30, 40), { x: 600, y: 50, w: 30, h: 40 })
    assert.deepEqual(nextArtboardRect([node('x')], 30, 40), { x: 0, y: 0, w: 30, h: 40 })
  })

  test('level pixels are inside when their block centre is, like level_clip in the worker', () => {
    const r: Rect = { x: 5, y: 3, w: 20, h: 17 }
    const inside = (level: number) => {
      const xs: number[] = []
      for (let o = 0; o < 20; o++) if (insideBoard(r, level, o, 4)) xs.push(o)
      return [xs[0], xs[xs.length - 1]]
    }
    assert.deepEqual(inside(0), [5, 19])
    assert.deepEqual(inside(1), [2, 11])
    assert.deepEqual(inside(2), [1, 5])
  })
})

describe('displayProgram with artboards', () => {
  test('begin and end of an artboard carry its rectangle and fill, other groups do not', () => {
    const program = displayProgram([...nodes, node('g1', { parent_id: 'G' }), node('G', { kind: 'group', blend_mode: 'pass-through' })])
    const begin = program.find((m) => m.id === 'B#begin')
    const end = program.find((m) => m.id === 'B')
    assert.deepEqual(begin?.board, { rect: B, fill: [10, 20, 30, 255] })
    assert.deepEqual(end?.board, { rect: B, fill: [10, 20, 30, 255] })
    assert.equal(begin?.isolated, false)
    assert.equal(program.find((m) => m.id === 'G#begin')?.board, undefined)
    assert.deepEqual(program.map((m) => m.id), ['loose', 'A#begin', 'a1', 'A', 'B#begin', 'b1', 'B', 'G#begin', 'g1', 'G'])
  })
})

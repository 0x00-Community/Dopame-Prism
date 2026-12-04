import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { TextSpec } from '../model/types.ts'
import { caretAt, fontString, imeAnchor, parseFont, selectionRects, verticalCaretMove, type TextLayout } from './text.ts'

const columns = (scale = 1): TextLayout => ({
  vertical: true,
  lines: [
    { start: 0, end: 3, x: 200 * scale, baseline: 100 * scale, ascent: 20 * scale, descent: 20 * scale, width: 120 * scale },
    { start: 4, end: 6, x: 152 * scale, baseline: 100 * scale, ascent: 20 * scale, descent: 20 * scale, width: 80 * scale },
  ],
  carets: [100, 140, 180, 220, 100, 140, 180].map((c) => c * scale),
  missing: [],
  bounds: { x: 132, y: 100, w: 88, h: 120 },
  scale,
})

const spec: TextSpec = { content: '中文测\n试。', font: '"PingFang SC"', size: 40, color: [0, 0, 0], x: 200, y: 100, align: 'left', leading: 48, antialias: true, vertical: true }

describe('vertical caret and selection geometry', () => {
  test('the caret is a bar across the column at the caret y', () => {
    assert.deepEqual(caretAt(columns(), 1), { x: 180, top: 140, bottom: 140, across: 40 })
    assert.deepEqual(caretAt(columns(), 5), { x: 132, top: 140, bottom: 140, across: 40 })
    assert.deepEqual(caretAt(columns(), 3), { x: 180, top: 220, bottom: 220, across: 40 })
  })

  test('a selection over two columns gives one rectangle per column, each one column wide', () => {
    assert.deepEqual(selectionRects(columns(), 1, 5), [
      { x: 180, y: 140, w: 40, h: 80 },
      { x: 132, y: 100, w: 40, h: 40 },
    ])
    assert.deepEqual(selectionRects(columns(), 5, 1), selectionRects(columns(), 1, 5))
    assert.deepEqual(selectionRects(columns(), 2, 2), [])
  })

  test('a selection that runs to the end of a wrapped column ends at the column end, not at the next column top', () => {
    const wrapped: TextLayout = {
      ...columns(),
      lines: [
        { start: 0, end: 3, x: 200, baseline: 100, ascent: 20, descent: 20, width: 120 },
        { start: 3, end: 5, x: 152, baseline: 100, ascent: 20, descent: 20, width: 80 },
      ],
      carets: [100, 140, 180, 100, 140, 180],
    }
    assert.deepEqual(selectionRects(wrapped, 2, 4), [
      { x: 180, y: 180, w: 40, h: 40 },
      { x: 132, y: 100, w: 40, h: 40 },
    ])
    const flat: TextLayout = {
      ...wrapped,
      vertical: false,
      lines: [
        { start: 0, end: 3, x: 10, baseline: 50, ascent: 30, descent: 10, width: 90 },
        { start: 3, end: 5, x: 10, baseline: 98, ascent: 30, descent: 10, width: 60 },
      ],
      carets: [10, 40, 70, 10, 40, 70],
    }
    assert.deepEqual(selectionRects(flat, 2, 4)[0], { x: 70, y: 20, w: 30, h: 40 })
  })

  test('up and down move along the column, left and right move to the next and previous column at the same height', () => {
    const l = columns()
    assert.equal(verticalCaretMove(l, spec.content, 1, 'ArrowDown'), 2)
    assert.equal(verticalCaretMove(l, spec.content, 1, 'ArrowUp'), 0)
    assert.equal(verticalCaretMove(l, spec.content, 0, 'ArrowUp'), 0)
    assert.equal(verticalCaretMove(l, spec.content, 6, 'ArrowDown'), 6)
    assert.equal(verticalCaretMove(l, spec.content, 1, 'ArrowLeft'), 5)
    assert.equal(verticalCaretMove(l, spec.content, 3, 'ArrowLeft'), 6)
    assert.equal(verticalCaretMove(l, spec.content, 5, 'ArrowRight'), 1)
    assert.equal(verticalCaretMove(l, spec.content, 5, 'ArrowLeft'), 6)
    assert.equal(verticalCaretMove(l, spec.content, 2, 'ArrowRight'), 0)
  })

  test('up and down step over both halves of a surrogate pair', () => {
    const content = 'a\u{20000}b'
    assert.equal(verticalCaretMove(columns(), content, 1, 'ArrowDown'), 3)
    assert.equal(verticalCaretMove(columns(), content, 3, 'ArrowUp'), 1)
  })

  test('the IME anchor follows the caret on the right edge of the column in document pixels', () => {
    assert.deepEqual(imeAnchor(columns(), spec, 1), { x: 220, y: 140 })
    assert.deepEqual(imeAnchor(columns(2), spec, 5), { x: 172, y: 140 })
    assert.deepEqual(imeAnchor(undefined, spec, 1), { x: 200, y: 100 })
    assert.deepEqual(imeAnchor(columns(), { ...spec, vertical: false }, 1), { x: 200, y: 100 })
  })
})

describe('font strings with trait prefixes and named styles', () => {
  test('the four classic styles keep the prefix form the worker and old documents use', () => {
    assert.equal(fontString('Helvetica', 'Regular'), '"Helvetica"')
    assert.equal(fontString('Helvetica', 'Bold Italic'), 'bold italic "Helvetica"')
    assert.equal(fontString('Helvetica', 'italic'), 'italic "Helvetica"')
    assert.deepEqual(parseFont('bold "Avenir Next"'), { family: 'Avenir Next', style: 'Bold' })
    assert.deepEqual(parseFont('"Avenir Next"'), { family: 'Avenir Next', style: 'Regular' })
  })

  test('other styles are written after the family and read back unchanged', () => {
    assert.equal(fontString('Avenir Next', 'Demi Bold'), '"Avenir Next" Demi Bold')
    assert.deepEqual(parseFont('"Avenir Next" Demi Bold'), { family: 'Avenir Next', style: 'Demi Bold' })
    assert.deepEqual(parseFont('"Helvetica Neue"  Condensed Black '), { family: 'Helvetica Neue', style: 'Condensed Black' })
    assert.deepEqual(parseFont('"Avenir Next" bold italic'), { family: 'Avenir Next', style: 'Bold Italic' })
    assert.deepEqual(parseFont('Menlo'), { family: 'Menlo', style: 'Regular' })
    for (const style of ['Regular', 'Bold', 'Italic', 'Bold Italic', 'Ultra Light', 'W6', 'Heavy Italic']) {
      assert.deepEqual(parseFont(fontString('Hiragino Sans', style)), { family: 'Hiragino Sans', style })
    }
  })
})

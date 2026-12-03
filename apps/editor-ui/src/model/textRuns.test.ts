import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { applyToAll, applyToRange, editContent, scaleText, styleAt } from './textRuns.ts'
import type { TextSpec } from './types.ts'

const base: TextSpec = { content: 'Hello 世界', font: '"Helvetica"', size: 40, color: [0, 0, 0], x: 0, y: 0, align: 'left', leading: 48, antialias: true }

describe('text runs', () => {
  test('styling a range splits runs and leaves the rest on the layer style', () => {
    const s = applyToRange(base, 6, 8, { size: 80, color: [255, 0, 0] })
    assert.deepEqual(s.runs, [{ length: 6 }, { length: 2, size: 80, color: [255, 0, 0] }])
    assert.equal(styleAt(s, 7).size, 80)
    assert.equal(styleAt(s, 0).size, 40)
    assert.equal(s.size, 40)
  })

  test('styling everything folds back into the layer fields', () => {
    const s = applyToRange(applyToRange(base, 0, 3, { size: 60 }), 3, 8, { size: 60 })
    assert.equal(s.runs, undefined)
    assert.equal(s.size, 60)
  })

  test('run lengths always cover the content', () => {
    const s = applyToRange(base, 2, 4, { underline: true })
    assert.equal((s.runs ?? []).reduce((n, r) => n + r.length, 0), s.content.length)
    const typed = editContent(s, 'Helxo 世界')
    assert.deepEqual(typed.runs, [{ length: 2 }, { length: 2, underline: true }, { length: 4 }])
    assert.equal((typed.runs ?? []).reduce((n, r) => n + r.length, 0), typed.content.length)
  })

  test('typed characters inherit the run before the caret and deletions shrink runs', () => {
    const s = applyToRange(base, 6, 8, { color: [255, 0, 0] })
    const typed = editContent(s, 'Hello 世界界')
    assert.deepEqual(typed.runs, [{ length: 6 }, { length: 3, color: [255, 0, 0] }])
    const cut = editContent(typed, 'Hello ')
    assert.equal(cut.runs, undefined)
  })

  test('whole-layer edits keep per-run overrides of other keys', () => {
    const s = applyToRange(base, 0, 5, { size: 20 })
    const all = applyToAll(s, { color: [0, 0, 255] })
    assert.deepEqual(all.color, [0, 0, 255])
    assert.equal(styleAt(all, 0).size, 20)
    assert.equal(styleAt(all, 7).size, 40)
  })

  test('a whole-layer character flag on text without runs goes into a run, so it can be turned off again', () => {
    const on = applyToAll(base, { tcy: true })
    assert.equal((on as { tcy?: boolean }).tcy, undefined)
    assert.deepEqual(on.runs, [{ tcy: true, length: base.content.length }])
    assert.equal(styleAt(on, 3).tcy, true)
    const off = applyToRange(on, 0, base.content.length, { tcy: false })
    assert.equal(off.runs, undefined)
    assert.deepEqual(applyToAll(base, { color: [1, 2, 3] }).runs, undefined)
  })

  test('character attributes at their defaults fold away, set ones stay in their run', () => {
    assert.equal(applyToRange(base, 0, 3, { caps: 'normal', position: 'normal', kerning: 'metrics', h_scale: 100, contextual: true, fractions: false }).runs, undefined)
    const s = applyToRange(base, 0, 3, { caps: 'small', kerning: -40, h_scale: 150, fractions: true })
    assert.deepEqual(s.runs, [{ length: 3, caps: 'small', kerning: -40, h_scale: 150, fractions: true }, { length: 5 }])
    assert.equal(styleAt(s, 1).kerning, -40)
    assert.equal(styleAt(s, 5).kerning, undefined)
  })

  test('ligatures keep an explicit true as well as false, because tracking only turns unset ligatures off', () => {
    const off = applyToRange(base, 0, 2, { ligatures: false })
    assert.deepEqual(off.runs, [{ length: 2, ligatures: false }, { length: 6 }])
    const on = applyToRange(off, 0, 2, { ligatures: true })
    assert.deepEqual(on.runs, [{ length: 2, ligatures: true }, { length: 6 }])
  })

  test('layer-level character defaults apply to every run and a run can turn them off', () => {
    const spec: TextSpec = { ...base, caps: 'small', dligatures: true }
    assert.equal(styleAt(spec, 4).caps, 'small')
    const s = applyToRange(spec, 0, 2, { caps: 'normal' })
    assert.deepEqual(s.runs, [{ length: 2, caps: 'normal' }, { length: 6 }])
    assert.equal(styleAt(s, 0).caps, 'normal')
    assert.equal(styleAt(s, 0).dligatures, true)
    assert.equal(styleAt(s, 5).caps, 'small')
    assert.equal(applyToRange(s, 0, 2, { caps: 'small' }).runs, undefined)
  })
})

describe('scaleText', () => {
  test('a proportional scale about a point scales size, leading, box and run sizes and maps the anchor', () => {
    const spec: TextSpec = { ...base, x: 10, y: 50, box: { w: 100, h: 40 }, indent_left: 3, space_after: 5, runs: [{ length: 6 }, { length: 2, size: 80, baseline_shift: 4 }] }
    const s = scaleText(spec, [2, 0, 0, 2, -10, -50])
    assert.ok(s)
    assert.deepEqual([s.x, s.y, s.size, s.leading], [10, 50, 80, 96])
    assert.deepEqual([s.indent_left, s.space_after, s.indent_first], [6, 10, undefined])
    assert.deepEqual(s.box, { w: 200, h: 80 })
    assert.deepEqual(s.runs, [{ length: 6 }, { length: 2, size: 160, baseline_shift: 8 }])
  })

  test('a move keeps the size', () => {
    const s = scaleText(base, [1, 0, 0, 1, 30, -5])
    assert.deepEqual(s && [s.x, s.y, s.size], [30, -5, 40])
  })

  test('rotation, skew, flips, non-uniform scale and projective matrices are refused', () => {
    assert.equal(scaleText(base, [0, 1, -1, 0, 0, 0]), null)
    assert.equal(scaleText(base, [1, 0, 0.3, 1, 0, 0]), null)
    assert.equal(scaleText(base, [-1, 0, 0, -1, 0, 0]), null)
    assert.equal(scaleText(base, [2, 0, 0, 1, 0, 0]), null)
    assert.equal(scaleText(base, [1, 0, 0, 0, 1, 0, 0, 0, 1]), null)
  })
})

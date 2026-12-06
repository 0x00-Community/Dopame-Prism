import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { afterWrite, answer, copyName, firstStep, freshSaveState, needsAnswer, openedHistory, precheck } from './saveFlow.ts'

const opened = { preserved: ['2 linked smart objects with their links and cached pixels'], degraded: ["smart object 'logo' links to 'logo.png', which is not in the file"], lost: [] }
const report = { preserved: [], degraded: ["layer 'Title': Photoshop data not written because the layer changed since it was opened (TySh)"], lost: ['1 alpha channel'] }

describe('save precheck', () => {
  test('the first save over the opened file lists what opening changed and what this save loses', () => {
    const p = precheck({ report, overwritesOriginal: 'yes', sameTargetAsLastSave: false, history: openedHistory(opened) })
    assert.deepEqual(p.unverified, opened.degraded)
    assert.deepEqual(p.degraded, report.degraded)
    assert.deepEqual(p.lost, report.lost)
    assert.deepEqual(firstStep(p), { kind: 'ask', precheck: p })
  })

  test('Save As to another file does not list what opening changed, only this save', () => {
    const p = precheck({ report, overwritesOriginal: 'no', sameTargetAsLastSave: false, history: openedHistory(opened) })
    assert.deepEqual(p.unverified, [])
    assert.deepEqual([...p.degraded, ...p.lost], [...report.degraded, ...report.lost])
  })

  test('a clean export of a clean document writes without asking', () => {
    const p = precheck({ report: { preserved: ['3 layers'], degraded: [], lost: [] }, overwritesOriginal: 'yes', sameTargetAsLastSave: false, history: openedHistory(null) })
    assert.equal(needsAnswer(p), false)
    assert.deepEqual(firstStep(p), { kind: 'write', to: 'target' })
    assert.equal(needsAnswer(precheck({ report: undefined, overwritesOriginal: 'no', sameTargetAsLastSave: false, history: freshSaveState().history })), false)
  })

  test('a repeated save to the same file asks again only for losses it has not accepted there', () => {
    const history = afterWrite(openedHistory(opened), report, 'yes')
    assert.equal(history.originalIntact, false)
    const again = precheck({ report, overwritesOriginal: 'yes', sameTargetAsLastSave: true, history })
    assert.equal(needsAnswer(again), false)
    const more = { ...report, lost: [...report.lost, '1 path'] }
    const next = precheck({ report: more, overwritesOriginal: 'yes', sameTargetAsLastSave: true, history })
    assert.deepEqual(next, { unverified: [], degraded: [], lost: ['1 path'] })
    const elsewhere = precheck({ report, overwritesOriginal: 'no', sameTargetAsLastSave: false, history })
    assert.equal(needsAnswer(elsewhere), true)
  })

  test('saving elsewhere first keeps the opened file intact for a later save over it', () => {
    const history = afterWrite(openedHistory(opened), report, 'no')
    assert.equal(history.originalIntact, true)
    const p = precheck({ report, overwritesOriginal: 'yes', sameTargetAsLastSave: false, history })
    assert.deepEqual(p.unverified, opened.degraded)
  })

  test('a target that only has the opened file\'s name lists what opening changed, once per target', () => {
    const p = precheck({ report: undefined, overwritesOriginal: 'maybe', sameTargetAsLastSave: false, history: openedHistory(opened) })
    assert.deepEqual(p.unverified, opened.degraded)
    const history = afterWrite(openedHistory(opened), undefined, 'maybe')
    assert.equal(history.originalIntact, true)
    assert.equal(needsAnswer(precheck({ report: undefined, overwritesOriginal: 'maybe', sameTargetAsLastSave: true, history })), false)
    assert.deepEqual(precheck({ report: undefined, overwritesOriginal: 'yes', sameTargetAsLastSave: false, history }).unverified, opened.degraded)
  })

  test('answers map to one write, a copy picker or nothing', () => {
    assert.deepEqual(answer('save'), { kind: 'write', to: 'target' })
    assert.deepEqual(answer('copy'), { kind: 'pickCopy' })
    assert.deepEqual(answer('cancel'), { kind: 'cancelled' })
  })

  test('copy names keep the extension and fresh state remembers the opened file', () => {
    assert.equal(copyName('poster.psb'), 'poster copy.psb')
    assert.equal(copyName('Untitled'), 'Untitled copy')
    const state = freshSaveState('handle', opened)
    assert.deepEqual(state, { original: 'handle', savedTo: null, history: { opened: opened.degraded, originalIntact: true, accepted: [] } })
  })
})

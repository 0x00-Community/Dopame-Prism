import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { afterCopy, afterWrite, answer, copyName, firstStep, freshSaveState, needsAnswer, openedHistory, precheck, sameFileVerdict, sameName, strongest } from './saveFlow.ts'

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

  test('a copy onto the document\'s own file asks even with nothing to list; an answered copy elsewhere writes', () => {
    const none = { unverified: [], degraded: [], lost: [] }
    assert.deepEqual(firstStep(none, 'copy', 'yes'), { kind: 'ask', precheck: none })
    assert.deepEqual(firstStep(none, 'copy', 'maybe'), { kind: 'ask', precheck: none })
    assert.deepEqual(firstStep(none, 'copy', 'no'), { kind: 'write', to: 'target' })
    assert.deepEqual(firstStep(none, 'save', 'yes'), { kind: 'write', to: 'target' })
    const listed = { unverified: [], degraded: ['16 bits per channel saved as 8'], lost: [] }
    assert.deepEqual(firstStep(listed, 'copy', 'no'), { kind: 'ask', precheck: listed })
    assert.deepEqual(firstStep(listed, 'copy', 'no', true), { kind: 'write', to: 'target' })
    assert.deepEqual(firstStep(listed, 'copy', 'yes', true), { kind: 'ask', precheck: listed })
  })

  test('a copy over the opened file marks it overwritten; a same-name file does not', () => {
    const h = openedHistory(opened)
    assert.equal(afterCopy(h, 'yes').originalIntact, false)
    assert.deepEqual(afterCopy(h, 'yes').accepted, [])
    assert.equal(afterCopy(h, 'maybe'), h)
    assert.equal(afterCopy(h, 'no'), h)
  })

  test('the same-file verdict trusts the entry, then the name unless the target does not exist yet', () => {
    const base = { sameHandle: false, sameEntry: false, sameName: true, targetExists: null }
    assert.equal(sameFileVerdict({ ...base, sameHandle: true, sameName: false }), 'yes')
    assert.equal(sameFileVerdict({ ...base, sameEntry: true }), 'yes')
    assert.equal(sameFileVerdict(base), 'maybe')
    assert.equal(sameFileVerdict({ ...base, targetExists: true }), 'maybe')
    assert.equal(sameFileVerdict({ ...base, targetExists: false }), 'no')
    assert.equal(sameFileVerdict({ ...base, sameName: false, targetExists: true }), 'no')
    assert.equal(sameName('Poster.PSD', 'poster.psd'), true)
    assert.equal(sameName('caf\u00e9.png', 'cafe\u0301.png'), true)
    assert.equal(sameName('poster.psd', 'poster.psb'), false)
    assert.equal(strongest('no', 'maybe'), 'maybe')
    assert.equal(strongest('maybe', 'yes', 'no'), 'yes')
    assert.equal(strongest(), 'no')
  })
})

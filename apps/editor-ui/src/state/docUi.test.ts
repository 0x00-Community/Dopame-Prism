import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { store, type AppState } from './store.ts'
import { keepDocUi, patchDocUi, renameDocUi, switchDocUi } from './docUi.ts'
import { DOC_UI_KEYS, MODAL_DEFAULTS, type DocUiState } from './slices/modal.ts'
import { PAINT_DEFAULTS } from './slices/paint.ts'
import { identityMesh } from '../model/geometry/warp.ts'
import { NO_WARP } from '../model/geometry/warpStyles.ts'

const DEFAULTS = { ...MODAL_DEFAULTS, ...PAINT_DEFAULTS }
const DOC_UI_DEFAULTS = Object.fromEntries(DOC_UI_KEYS.map((k) => [k, DEFAULTS[k]])) as unknown as DocUiState

function state(patch: Record<string, unknown>): AppState {
  return { ...store.state, ...patch } as AppState
}

const box = { x: 1, y: 2, w: 30, h: 40 }
const transform = { layerId: 'L1', bounds: box, sx: 2, sy: 1, angle: 0, tx: 5, ty: 0 }
const warp = { layerId: 'L2', box, grid: 'default' as const, cols: 1, rows: 1, mesh: identityMesh(box, 1, 1), style: NO_WARP, selected: null, split: null }

describe('per-document drafts', () => {
  test('a switch parks the outgoing drafts and restores the incoming ones', () => {
    const s = state({ activeDoc: 'a', transform, docUi: { b: { ...DOC_UI_DEFAULTS, warp } } })
    const out = switchDocUi(s, 'b', ['a', 'b'])
    assert.equal(out.transform, null)
    assert.equal(out.warp, warp)
    assert.deepEqual(Object.keys(out.docUi), ['a'])
    assert.equal(out.docUi.a?.transform, transform)
    assert.equal(out.docUi.a?.warp, null)
  })

  test('an idle document leaves no entry and a document without one starts idle', () => {
    const out = switchDocUi(state({ activeDoc: 'a', docUi: {} }), 'b', ['a', 'b'])
    assert.deepEqual(out.docUi, {})
    for (const k of DOC_UI_KEYS) assert.equal(out[k], DEFAULTS[k])
  })

  test('entries of closed documents are dropped', () => {
    const parked = { ...DOC_UI_DEFAULTS, transform }
    const s = state({ activeDoc: 'a', textEdit: { layerId: null, spec: {} }, docUi: { c: parked, d: parked } })
    assert.deepEqual(Object.keys(switchDocUi(s, 'd', ['d']).docUi), [])
    assert.deepEqual(Object.keys(keepDocUi(s, ['a', 'c']).docUi), ['c'])
  })

  test('patchDocUi writes the active fields or the parked entry of the named document', () => {
    const s = state({ activeDoc: 'a', transform, docUi: { b: { ...DOC_UI_DEFAULTS, warp, crop: box } } })
    assert.deepEqual(patchDocUi(s, 'a', () => ({ transform: null })), { transform: null })
    const b = patchDocUi(s, 'b', () => ({ warp: null }))
    assert.equal(b.docUi?.b?.warp, null)
    assert.equal(b.docUi?.b?.crop, box)
    assert.deepEqual(patchDocUi({ ...s, ...b } as AppState, 'b', () => ({ crop: null })).docUi, {})
    assert.deepEqual(patchDocUi(s, 'z', () => ({ crop: box })), {})
  })

  test('a document message is parked only when given and comes back as the status', () => {
    const s = state({ activeDoc: 'a', transform, status: 'Press Enter', docStatus: 'Press Enter', notice: null, docUi: {} })
    const out = switchDocUi(s, 'b', ['a', 'b'], 'Press Enter')
    assert.equal(out.status, '')
    assert.equal(out.docUi.a?.docStatus, 'Press Enter')
    const back = switchDocUi({ ...s, ...out, activeDoc: 'b', status: 'Saved' } as AppState, 'a', ['a', 'b'])
    assert.equal(back.status, 'Press Enter')
    assert.equal(back.docStatus, 'Press Enter')
    assert.equal(switchDocUi(state({ activeDoc: 'a', status: 'Saved', docStatus: 'Press Enter', docUi: {} }), 'b', ['a', 'b']).status, 'Saved')
    assert.deepEqual(switchDocUi(state({ activeDoc: 'a', status: 'No', docStatus: 'No', docUi: {} }), 'b', ['a', 'b'], 'No').docUi, {})
  })

  test('ruler, colour samplers and clone sources stay with their document', () => {
    const ruler = { x0: 1, y0: 2, x1: 30, y1: 40 }
    const samplers = [{ x: 3, y: 4 }]
    const slots = [{ source: { x: 5, y: 6 }, offset: null, xf: PAINT_DEFAULTS.cloneXf }, null, null, null, null]
    const s = state({ activeDoc: 'a', ruler, samplers, cloneSource: { x: 7, y: 8 }, cloneOffset: [1, 1], cloneSlot: 1, cloneSlots: slots, docUi: {} })
    const out = switchDocUi(s, 'b', ['a', 'b'])
    assert.equal(out.ruler, null)
    assert.deepEqual(out.samplers, [])
    assert.equal(out.cloneSource, null)
    assert.equal(out.cloneSlot, 0)
    assert.equal(out.cloneSlots, PAINT_DEFAULTS.cloneSlots)
    assert.equal(out.docUi.a?.ruler, ruler)
    assert.equal(out.docUi.a?.cloneSlots, slots)
    const back = switchDocUi({ ...s, ...out, activeDoc: 'b' } as AppState, 'a', ['a', 'b'])
    assert.equal(back.samplers, samplers)
    assert.deepEqual(back.cloneOffset, [1, 1])
    assert.equal(back.cloneSlot, 1)
    assert.deepEqual(back.docUi, {})
    const cleared = state({ activeDoc: 'a', samplers: [], cloneSlots: [null, null, null, null, null], docUi: {} })
    assert.deepEqual(switchDocUi(cleared, 'b', ['a', 'b']).docUi, {})
  })

  test('the selected guide and the selected note stay with their document', () => {
    const guide = { doc: 'a', axis: 'v' as const, index: 1, pos: 40 }
    const s = state({ activeDoc: 'a', guideSelected: guide, noteSelected: 2, docUi: {} })
    const out = switchDocUi(s, 'b', ['a', 'b'])
    assert.equal(out.guideSelected, null)
    assert.equal(out.noteSelected, null)
    assert.equal(out.docUi.a?.guideSelected, guide)
    assert.equal(out.docUi.a?.noteSelected, 2)
    const inB = { ...s, ...out, activeDoc: 'b', noteSelected: 0 } as AppState
    const back = switchDocUi(inB, 'a', ['a', 'b'])
    assert.equal(back.guideSelected, guide)
    assert.equal(back.noteSelected, 2)
    assert.equal(back.docUi.b?.noteSelected, 0)
    assert.deepEqual(switchDocUi(state({ activeDoc: 'a', guideSelected: null, noteSelected: null, docUi: {} }), 'b', ['a', 'b']).docUi, {})
  })

  test('renameDocUi moves an entry to the replacement session id', () => {
    const parked = { ...DOC_UI_DEFAULTS, warp }
    assert.deepEqual(renameDocUi({ old: parked }, 'old', 'new'), { new: parked })
    const map = { other: parked }
    assert.equal(renameDocUi(map, 'old', 'new'), map)
  })
})

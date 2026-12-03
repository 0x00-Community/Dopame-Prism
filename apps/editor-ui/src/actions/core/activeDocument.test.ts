import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { EditOp } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { setActiveDocument } from './activeDocument.ts'
import { activeModal, keyModal, switchDocument } from './modal.ts'
import { discardDocument } from '../document/documents.ts'
import { removeEdit } from '../paint/remove.ts'
import { identityMesh } from '../../model/geometry/warp.ts'
import { NO_WARP } from '../../model/geometry/warpStyles.ts'

interface Fake {
  readonly session: DocumentSession
  readonly calls: string[]
  finish: () => void
}

function fake(id: string): Fake {
  const calls: string[] = []
  const layer = { id: 'L1', name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null, bounds: { x: 0, y: 0, w: 8, h: 8 } }
  const f: Fake = {
    calls,
    finish: () => undefined,
    session: {
      id,
      snapshot: { width: 64, height: 32, name: id },
      activeLayer: layer,
      activeLayerId: 'L1',
      layers: [layer],
      channelTarget: null,
      maskTarget: false,
      quickMask: null,
      display: {
        setTransform: (layerId: string | null) => calls.push(`setTransform ${layerId}`),
        setFloat: () => calls.push('setFloat'),
        setFilter: (layerId: string | null) => calls.push(`setFilter ${layerId}`),
        setHidden: (layerId: string | null) => calls.push(`setHidden ${layerId}`),
      },
      cancelRunning: () => calls.push('cancelRunning'),
      dropPreview: async () => {
        calls.push('dropPreview')
      },
      commit: (label: string, ops: EditOp[]) => {
        calls.push(`commit ${label} ${ops.length}`)
        return new Promise<void>((resolve) => {
          f.finish = resolve
        })
      },
      close: () => calls.push('close'),
    } as unknown as DocumentSession,
  }
  return f
}

function open(...docs: Fake[]): void {
  store.set({ docs: docs.map((d) => d.session) as AppState['docs'], activeDoc: docs[0]!.session.id, docUi: {}, notice: null, status: '', tool: 'move' })
  for (const k of DRAFTS) store.set({ [k]: null } as Partial<AppState>)
}

const DRAFTS = ['transform', 'warp', 'puppet', 'perspWarp', 'removeDraft', 'crop', 'perspCrop', 'textEdit', 'draft', 'penSubpath', 'activePath', 'caFill', 'iris', 'tiltShift', 'fieldBlur'] as const

const box = { x: 0, y: 0, w: 8, h: 8 }
const quad = [
  [0, 0],
  [8, 0],
  [8, 8],
  [0, 8],
]

const PARKED: Readonly<Partial<Record<(typeof DRAFTS)[number], unknown>>>[] = [
  { transform: { layerId: 'L1', bounds: box, sx: 2, sy: 1, angle: 0.5, tx: 3, ty: 4 } },
  { warp: { layerId: 'L1', box, grid: 'default', cols: 1, rows: 1, mesh: identityMesh(box, 1, 1), style: NO_WARP, selected: null, split: null } },
  { puppet: { layerId: 'L1', pins: [{ x: 1, y: 1, dx: 2, dy: 0, rotate: 0 }], selected: 0 } },
  { perspWarp: { layerId: 'L1', mode: 'layout', planes: [] } },
  { removeDraft: { strokes: [{ size: 20, dabs: [1, 1, 5, 5] }], live: false, version: 3 } },
  { crop: { x: 1, y: 2, w: 30, h: 20 } },
  { perspCrop: quad },
  { textEdit: { layerId: null, spec: { content: 'Parked' }, sel: [2, 4] } },
  { draft: { kind: 'polygon', points: [1, 1, 9, 1, 9, 9], cursor: [5, 5], mode: 'new' } },
  { penSubpath: 0, activePath: 'work' },
]

describe('setActiveDocument and the per-document modal edits', () => {
  test('each parkable modal edit stays with its document across a switch and comes back unchanged', () => {
    for (const draft of PARKED) {
      const a = fake('a')
      const b = fake('b')
      open(a, b)
      store.set(draft as Partial<AppState>)
      setActiveDocument('b')
      for (const k of Object.keys(draft)) assert.equal(store.state[k as keyof AppState], null, `${k} is not shown on b`)
      assert.deepEqual(a.calls, [], `${Object.keys(draft)[0]} was not cancelled on a`)
      assert.ok(store.state.docUi.a)
      setActiveDocument('a')
      for (const [k, v] of Object.entries(draft)) assert.equal(store.state[k as keyof AppState], v, `${k} is back on a`)
      assert.deepEqual(store.state.docUi, {})
    }
  })

  test('a document keeps its own draft while another document has one parked', () => {
    const a = fake('a')
    const b = fake('b')
    open(a, b)
    const mine = PARKED[0]!.transform
    const theirs = { layerId: 'L1', bounds: box, sx: 1, sy: 1, angle: 0, tx: 9, ty: 0 }
    store.set({ transform: mine } as Partial<AppState>)
    setActiveDocument('b')
    store.set({ transform: theirs } as Partial<AppState>)
    assert.equal(keyModal()?.id, 'transform')
    setActiveDocument('a')
    assert.equal(store.state.transform, mine)
    setActiveDocument('b')
    assert.equal(store.state.transform, theirs)
  })

  test('the Blur Gallery and Content-Aware Fill refuse a tab switch, other switches cancel them', () => {
    const a = fake('a')
    const b = fake('b')
    open(a, b)
    const fieldBlur = { pins: [{ x: 1, y: 1, blur: 15 }], selected: 0 }
    store.set({ fieldBlur })
    assert.equal(switchDocument('b'), false)
    assert.equal(store.state.activeDoc, 'a')
    assert.equal(store.state.fieldBlur, fieldBlur)
    assert.match(store.state.notice?.text ?? '', /Field Blur is open/)
    const caFill = { sampling: 'auto', output: 'current', brush: 40, color: 'default', rotation: 'none', scale: false, mirror: false, seed: 1, version: 0 } as const
    store.set({ fieldBlur: null, caFill, notice: null })
    assert.equal(switchDocument('b'), false)
    assert.match(store.state.notice?.text ?? '', /Content-Aware Fill is open/)
    setActiveDocument('b')
    assert.equal(store.state.caFill, null)
    assert.deepEqual(store.state.docUi, {})
    assert.equal(switchDocument('a'), true)
    assert.equal(store.state.activeDoc, 'a')
  })

  test('closing the active document ends its modal edits and restores the next one', () => {
    const a = fake('a')
    const b = fake('b')
    open(b, a)
    store.set({ warp: PARKED[1]!.warp } as Partial<AppState>)
    setActiveDocument('a')
    store.set({ transform: PARKED[0]!.transform } as Partial<AppState>)
    discardDocument('a')
    assert.deepEqual(a.calls, ['setTransform L1', 'close'])
    assert.equal(store.state.activeDoc, 'b')
    assert.equal(store.state.transform, null)
    assert.equal(store.state.warp, PARKED[1]!.warp)
  })

  test('closing a document that is not active drops its parked drafts without touching the active ones', () => {
    const a = fake('a')
    const b = fake('b')
    open(a, b)
    store.set({ crop: box })
    setActiveDocument('b')
    store.set({ textEdit: PARKED[7]!.textEdit } as Partial<AppState>)
    discardDocument('a')
    assert.deepEqual(store.state.docUi, {})
    assert.equal(store.state.textEdit, PARKED[7]!.textEdit)
    assert.deepEqual(b.calls, [])
  })

  test('batch processing ends the drafts of the documents it switches between, worker recovery keeps them', () => {
    const a = fake('a')
    const b = fake('b')
    open(a, b)
    store.set({ warp: PARKED[1]!.warp } as Partial<AppState>)
    setActiveDocument('b')
    store.set({ puppet: PARKED[2]!.puppet } as Partial<AppState>)
    setActiveDocument('a', () => ({}), { modals: 'end' })
    assert.equal(store.state.warp, null)
    assert.equal(store.state.puppet, null)
    assert.deepEqual(store.state.docUi, {})
    assert.deepEqual(a.calls, ['setFilter null'])
    assert.deepEqual(b.calls, ['setFilter null'])
    store.set({ transform: PARKED[0]!.transform } as Partial<AppState>)
    setActiveDocument('b', () => ({}), { modals: 'keep' })
    assert.equal(store.state.transform, PARKED[0]!.transform)
    assert.equal(activeModal()?.id, 'transform')
    store.set({ transform: null, activeDoc: null, docs: [] })
  })

  test('a Remove commit that finishes after a switch trims the draft of its own document', async () => {
    const a = fake('a')
    const b = fake('b')
    open(a, b)
    const first = { size: 20, dabs: [1, 1, 5, 5] }
    store.set({ removeDraft: { strokes: [first], live: false, version: 1 } })
    removeEdit.commit()
    assert.deepEqual(a.calls, ['commit Remove Tool 1'])
    setActiveDocument('b')
    const other = { strokes: [{ size: 10, dabs: [2, 2, 3, 3] }], live: false, version: 7 }
    store.set({ removeDraft: other })
    a.finish()
    await new Promise((resolve) => setTimeout(resolve, 0))
    assert.equal(store.state.removeDraft, other)
    assert.deepEqual(store.state.docUi, {})
    setActiveDocument('a')
    assert.equal(store.state.removeDraft, null)
    store.set({ removeDraft: null, activeDoc: null, docs: [] })
  })
})

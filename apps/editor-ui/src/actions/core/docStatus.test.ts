import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { setViewport, viewportPort } from '../../platform/viewport.ts'
import { notify } from '../../state/notify.ts'
import { setActiveDocument } from './activeDocument.ts'
import { switchDocument } from './modal.ts'
import { removeEdit } from '../paint/remove.ts'

const HINT = 'Brush over more, then press Enter (✓) to remove or Esc to cancel.'

function fake(id: string, finish: { done: () => void } = { done: () => undefined }): DocumentSession {
  const layer = { id: 'L1', name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null }
  return {
    id,
    snapshot: { width: 64, height: 32, name: id },
    activeLayer: layer,
    activeLayerId: 'L1',
    layers: [layer],
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    display: { setTransform: () => undefined, setFilter: () => undefined, setHidden: () => undefined },
    cancelRunning: () => undefined,
    dropPreview: async () => undefined,
    commit: () =>
      new Promise<void>((resolve) => {
        finish.done = resolve
      }),
    close: () => undefined,
  } as unknown as DocumentSession
}

function open(...docs: DocumentSession[]): void {
  store.set((s) => ({ docs: docs as AppState['docs'], activeDoc: docs[0]!.id, docUi: {}, notice: null, status: '', docStatus: null, tool: 'remove', removeDraft: null, remove: { ...s.remove, eachStroke: false } }))
}

function strokeRemove(): void {
  assert.equal(removeEdit.beginStroke(20), true)
  removeEdit.addDabs([1, 1, 2, 2])
  removeEdit.endStroke()
}

const strokes = (): number | undefined => store.state.removeDraft?.strokes.length

const settle = () => new Promise((resolve) => setTimeout(resolve, 0))

describe('status bar text per document', () => {
  test('a modal hint leaves with its document and comes back while the modal is parked', () => {
    const saved = viewportPort()
    setViewport({ width: 10, height: 10, dpr: 1, invalidate: () => undefined })
    open(fake('a'), fake('b'))
    strokeRemove()
    assert.equal(store.state.status, HINT)
    assert.equal(switchDocument('b'), true)
    assert.equal(store.state.status, '')
    assert.equal(store.state.removeDraft, null)
    assert.equal(switchDocument('a'), true)
    assert.equal(store.state.status, HINT)
    assert.equal(strokes(), 1)
    removeEdit.cancel()
    assert.equal(store.state.status, '')
    setViewport(saved)
  })

  test('a refusal on a document without a modal edit is cleared on a switch and does not come back', () => {
    open(fake('a'), fake('b'))
    notify('refusal', 'Could not use the clone stamp because the area to clone has not been defined (Option-click to define a source point).')
    assert.ok(store.state.notice)
    setActiveDocument('b')
    assert.equal(store.state.status, '')
    assert.equal(store.state.notice, null)
    setActiveDocument('a')
    assert.equal(store.state.status, '')
  })

  test('a refusal shown over a parked modal edit comes back with it', () => {
    open(fake('a'), fake('b'))
    const transform = { layerId: 'L1', bounds: { x: 0, y: 0, w: 8, h: 8 }, sx: 2, sy: 1, angle: 0, tx: 3, ty: 4 }
    store.set({ transform } as Partial<AppState>)
    notify('refusal', 'Could not transform it because the target layer is an adjustment layer.')
    setActiveDocument('b')
    assert.equal(store.state.status, '')
    setActiveDocument('a')
    assert.equal(store.state.transform, transform)
    assert.equal(store.state.status, 'Could not transform it because the target layer is an adjustment layer.')
    assert.equal(store.state.notice, null)
    store.set({ transform: null })
  })

  test('application messages stay on the status bar across a switch', () => {
    open(fake('a'), fake('b'))
    notify('info', 'The image engine restarted. Recovered a. Undo history was not kept.')
    setActiveDocument('b')
    assert.equal(store.state.status, 'The image engine restarted. Recovered a. Undo history was not kept.')
    assert.ok(store.state.notice)
    store.set({ status: 'Encoding b.png…' })
    setActiveDocument('a')
    assert.equal(store.state.status, 'Encoding b.png…')
    notify('refusal', 'The WebGPU device was lost and could not be recreated (x). Save your work and reload the editor.', 'app')
    setActiveDocument('b')
    assert.match(store.state.status, /WebGPU device was lost/)
  })

  test('a newer application message replaces the hint, so the hint is not parked', () => {
    const saved = viewportPort()
    setViewport({ width: 10, height: 10, dpr: 1, invalidate: () => undefined })
    open(fake('a'), fake('b'))
    strokeRemove()
    store.set({ status: 'Copied 8 × 8 px.' })
    setActiveDocument('b')
    assert.equal(store.state.status, 'Copied 8 × 8 px.')
    setActiveDocument('a')
    assert.equal(store.state.status, 'Copied 8 × 8 px.')
    assert.ok(store.state.removeDraft)
    removeEdit.cancel()
    setViewport(saved)
  })

  test('a Remove commit that returns after a switch clears its own hint and leaves the other status alone', async () => {
    const saved = viewportPort()
    setViewport({ width: 10, height: 10, dpr: 1, invalidate: () => undefined })
    const finish = { done: () => undefined }
    open(fake('a', finish), fake('b'))
    strokeRemove()
    strokeRemove()
    removeEdit.commit()
    assert.equal(store.state.status, 'Removing…')
    store.set({ removeDraft: { ...store.state.removeDraft!, strokes: [...store.state.removeDraft!.strokes, { size: 5, dabs: [3, 3, 4, 4] }] } })
    setActiveDocument('b')
    assert.equal(store.state.docUi.a?.docStatus, 'Removing…')
    notify('status', 'b is busy', 'document')
    finish.done()
    await settle()
    assert.equal(store.state.status, 'b is busy')
    assert.equal(store.state.docUi.a?.docStatus, null)
    setActiveDocument('a')
    assert.equal(store.state.status, '')
    assert.equal(strokes(), 1)
    removeEdit.cancel()
    setViewport(saved)
  })
})

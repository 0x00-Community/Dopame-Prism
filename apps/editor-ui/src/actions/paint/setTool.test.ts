import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import type { SelectionDraft } from '../../state/slices/modal.ts'
import { setViewport, viewportPort } from '../../platform/viewport.ts'
import { setActiveDocument } from '../core/activeDocument.ts'
import { setTool } from './text.ts'

function fake(id: string, width: number, height: number): DocumentSession {
  return { id, snapshot: { width, height, name: id }, display: { setTransform: () => undefined, setFilter: () => undefined, setHidden: () => undefined } } as unknown as DocumentSession
}

const polygon: SelectionDraft = { kind: 'polygon', points: [1, 1, 9, 1, 9, 9], cursor: [5, 5], mode: 'replace' }
const magnetic: SelectionDraft = { ...polygon, magnetic: true, live: [] }
const box = { x: 3, y: 4, w: 20, h: 10 }

function open(tool: AppState['tool']): void {
  const docs = [fake('a', 64, 32), fake('b', 40, 30)]
  store.set({ docs: docs as AppState['docs'], activeDoc: 'a', docUi: {}, tool, draft: null, crop: null, textEdit: null, status: '', docStatus: null })
}

function withViewport(run: () => void): void {
  const saved = viewportPort()
  setViewport({ width: 10, height: 10, dpr: 1, invalidate: () => undefined })
  try {
    run()
  } finally {
    setViewport(saved)
  }
}

describe('setTool and the drafts parked on other documents', () => {
  test('picking tools on B leaves the polygon parked on A, and picking its tool on A resumes it', () =>
    withViewport(() => {
      open('polygon')
      store.set({ draft: polygon })
      setActiveDocument('b')
      setTool('brush')
      setTool('marquee')
      assert.equal(store.state.docUi.a?.draft, polygon)
      setActiveDocument('a')
      assert.equal(store.state.draft, polygon)
      setTool('polygon')
      assert.equal(store.state.draft, polygon)
      assert.equal(store.state.tool, 'polygon')
    }))

  test('a parked magnetic lasso resumes only with the Magnetic Lasso', () =>
    withViewport(() => {
      open('magneticLasso')
      store.set({ draft: magnetic })
      setActiveDocument('b')
      setTool('brush')
      setActiveDocument('a')
      setTool('polygon')
      assert.equal(store.state.draft, null)
    }))

  test('picking tools on B leaves the crop box parked on A, and picking Crop on A keeps it', () =>
    withViewport(() => {
      open('crop')
      store.set({ crop: box })
      setActiveDocument('b')
      setTool('brush')
      assert.equal(store.state.crop, null)
      setTool('crop')
      assert.deepEqual(store.state.crop, { x: 0, y: 0, w: 40, h: 30 })
      setTool('brush')
      assert.equal(store.state.docUi.a?.crop, box)
      setActiveDocument('a')
      setTool('crop')
      assert.equal(store.state.crop, box)
    }))

  test('on the active document a tool switch still clears the draft and resets the crop box', () =>
    withViewport(() => {
      open('polygon')
      store.set({ draft: polygon })
      setTool('polygon')
      assert.equal(store.state.draft, null)
      store.set({ draft: polygon })
      setTool('brush')
      assert.equal(store.state.draft, null)
      setTool('polygon')
      assert.equal(store.state.draft, null)
      setTool('crop')
      store.set({ crop: box })
      setTool('crop')
      assert.deepEqual(store.state.crop, { x: 0, y: 0, w: 64, h: 32 })
      store.set({ crop: box })
      setTool('brush')
      assert.equal(store.state.crop, null)
      setTool('crop')
      assert.deepEqual(store.state.crop, { x: 0, y: 0, w: 64, h: 32 })
      setTool('brush')
    }))

  test('a parked draft whose tool is not picked again is cleared by the next tool switch on its document', () =>
    withViewport(() => {
      open('polygon')
      store.set({ draft: polygon })
      setActiveDocument('b')
      setTool('brush')
      setActiveDocument('a')
      setTool('marquee')
      assert.equal(store.state.draft, null)
      assert.deepEqual(store.state.docUi, {})
    }))
})

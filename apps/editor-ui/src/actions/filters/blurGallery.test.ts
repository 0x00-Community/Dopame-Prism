import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { setViewport, viewportPort } from '../../platform/viewport.ts'
import { BLUR_PREVIEW_DELAY, blurGallery } from './blurGallery.ts'

interface FakeDoc {
  readonly session: DocumentSession
  readonly calls: string[]
}

function fakeDoc(kind = 'pixel'): FakeDoc {
  const calls: string[] = []
  const layer = { id: 'L1', name: 'Layer 1', kind, visible: true, parent_id: null }
  const session = {
    id: 'blur-doc',
    snapshot: { width: 200, height: 100 },
    activeLayer: layer,
    activeLayerId: 'L1',
    layers: [layer],
    channelTarget: null,
    maskTarget: false,
    quickMask: null,
    cancelRunning: () => calls.push('cancel'),
    dropPreview: async () => {
      calls.push('drop')
    },
  } as unknown as DocumentSession
  return { session, calls }
}

function open(doc: FakeDoc): void {
  store.set({ docs: [doc.session] as AppState['docs'], activeDoc: doc.session.id, fieldBlur: null, status: '', notice: null, filterEdit: null })
}

const wait = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms))

const gallery = blurGallery({
  key: 'fieldBlur',
  name: 'Test Blur',
  init: (w, h) => ({ pins: [{ x: w / 2, y: h / 2, blur: 15 }], selected: 0 }) as NonNullable<AppState['fieldBlur']>,
  filterOf: () => null,
})

describe('blurGallery', () => {
  test('begin puts the default draft from the document size, redraws once and previews after the delay', async () => {
    const saved = viewportPort()
    let redraws = 0
    setViewport({ width: 10, height: 10, dpr: 1, invalidate: () => redraws++ })
    const doc = fakeDoc()
    open(doc)
    gallery.begin()
    assert.deepEqual(gallery.current(), { pins: [{ x: 100, y: 50, blur: 15 }], selected: 0 })
    assert.equal(redraws, 1)
    assert.deepEqual(doc.calls, [])
    await wait(BLUR_PREVIEW_DELAY + 60)
    assert.deepEqual(doc.calls, ['cancel', 'drop'])
    gallery.cancel()
    setViewport(saved)
  })

  test('set debounces the preview and cancel stops the pending one', async () => {
    const doc = fakeDoc()
    open(doc)
    gallery.begin()
    const draft = gallery.current()!
    gallery.set({ ...draft, selected: 0 })
    gallery.set({ ...draft, selected: 0 })
    await wait(BLUR_PREVIEW_DELAY + 60)
    assert.deepEqual(doc.calls, ['cancel', 'drop'])
    gallery.set(draft)
    gallery.cancel()
    assert.equal(gallery.current(), null)
    await wait(BLUR_PREVIEW_DELAY + 60)
    assert.deepEqual(doc.calls, ['cancel', 'drop', 'cancel', 'drop'])
  })

  test('a type layer is refused with the rasterize wording and no draft', () => {
    open(fakeDoc('text'))
    gallery.begin()
    assert.equal(gallery.current(), null)
    assert.equal(store.state.status, 'This type layer must be rasterized before using Test Blur (Layer > Rasterize Type).')
    store.set({ docs: [], activeDoc: null, status: '', notice: null })
  })
})

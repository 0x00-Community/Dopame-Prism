import assert from 'node:assert/strict'
import { beforeEach, describe, test } from 'node:test'
import type { LayerNode } from '../../model/types.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { guardLayer, type LayerGuard } from './guard.ts'
import { channelArg } from './internal.ts'

const FULL: LayerGuard = { group: 'run it', hidden: 'run it', text: 'running it', mask: 'Pixels only.', locks: { verb: 'run it', refuse: ['pixels'] } }

function fakeDoc(layer: Record<string, unknown> | null, patch: Record<string, unknown> = {}): DocumentSession {
  const node = layer ? ({ id: 'L1', name: 'Layer 1', kind: 'pixel', visible: true, parent_id: null, ...layer } as unknown as LayerNode) : null
  return { activeLayer: node, activeLayerId: node?.id ?? '', layers: node ? [node] : [], channelTarget: null, maskTarget: false, quickMask: null, ...patch } as unknown as DocumentSession
}

function refusal(doc: DocumentSession, guard: LayerGuard = FULL): string | null {
  store.set({ status: '', notice: null })
  const layer = guardLayer(doc, guard)
  if (layer) return null
  return store.state.status
}

describe('guardLayer', () => {
  beforeEach(() => store.set({ status: '', notice: null }))

  test('passes a visible, unlocked pixel layer and returns it', () => {
    const doc = fakeDoc({})
    assert.equal(guardLayer(doc, FULL), doc.activeLayer)
    assert.equal(store.state.notice, null)
  })

  test('returns null without a notice when there is no active layer', () => {
    store.set({ status: '', notice: null })
    assert.equal(guardLayer(fakeDoc(null), FULL), null)
    assert.equal(store.state.notice, null)
  })

  test('refuses groups, adjustment layers and hidden layers in that order', () => {
    assert.equal(refusal(fakeDoc({ kind: 'group', visible: false })), 'Could not run it because the target layer is a group.')
    assert.equal(refusal(fakeDoc({ kind: 'adjustment' })), 'Could not run it because the target layer is an adjustment layer.')
    assert.equal(refusal(fakeDoc({ visible: false })), 'Could not run it because the target layer is hidden.')
    assert.equal(store.state.notice?.kind, 'refusal')
  })

  test('names the rasterize command for type, shape, smart and fill layers', () => {
    assert.equal(refusal(fakeDoc({ kind: 'text' })), 'This type layer must be rasterized before running it (Layer > Rasterize Type).')
    assert.equal(refusal(fakeDoc({ kind: 'shape' })), 'This shape layer must be rasterized before running it (Layer > Rasterize Shape).')
    assert.equal(refusal(fakeDoc({ kind: 'smart' }), { ...FULL, smartFilters: true }), null)
    assert.equal(refusal(fakeDoc({ kind: 'fill' })), 'This fill layer must be rasterized before running it (Layer > Rasterize Fill Content).')
  })

  test('a layer mask target skips the layer-kind checks but meets the mask refusal', () => {
    assert.equal(refusal(fakeDoc({ kind: 'text' }, { maskTarget: true })), 'Pixels only.')
    const noMask = { ...FULL, mask: undefined }
    assert.equal(refusal(fakeDoc({ kind: 'group' }, { maskTarget: true }), noMask), null)
  })

  test('channels pass unless the command refuses masks, with the Quick Mask wording', () => {
    assert.equal(refusal(fakeDoc({ kind: 'text' }, { channelTarget: 'a1' }), { ...FULL, mask: undefined }), null)
    assert.equal(refusal(fakeDoc({}, { channelTarget: 'a1' })), 'This command does not work on an alpha channel yet.')
    assert.equal(refusal(fakeDoc({}, { channelTarget: 'q', quickMask: {} })), 'This command does not work in Quick Mask mode yet.')
  })

  test('refuses a layer whose refused lock is on', () => {
    const locks = { transparent: false, pixels: true, position: false, all: false }
    assert.equal(refusal(fakeDoc({ locks })), 'Could not run it because the layer is locked.')
    assert.equal(refusal(fakeDoc({ locks: { ...locks, pixels: false, position: true } })), null)
    assert.equal(refusal(fakeDoc({ locks: { ...locks, pixels: false, all: true } })), 'Could not run it because the layer is locked.')
    store.set({ status: '', notice: null })
  })
})

describe('smart objects', () => {
  test('ask to rasterize instead of editing the pixels, naming the layer and what is lost', () => {
    store.set({ dialog: null, rasterizePrompt: null, status: '', notice: null })
    assert.equal(guardLayer(fakeDoc({ kind: 'smart', name: 'Logo' }), FULL), null)
    assert.equal(store.state.dialog, 'rasterizeSmart')
    assert.deepEqual(store.state.rasterizePrompt, { layer: 'L1', name: 'Logo', link: null, before: 'running it' })
    assert.equal(store.state.notice, null)
    store.set({ dialog: null, rasterizePrompt: null })
  })

  test('a linked smart object names its file so the prompt can say the link is not kept', () => {
    const file = { id: '5a96c402', name: 'linked-layer.png', type: 'png ', sha256: '', size: 0, linked: true }
    store.set({ dialog: null, rasterizePrompt: null })
    assert.equal(guardLayer(fakeDoc({ kind: 'smart', name: 'linked-png', smart: { file } }), { text: 'filling it' }), null)
    assert.deepEqual(store.state.rasterizePrompt, { layer: 'L1', name: 'linked-png', link: 'linked-layer.png', before: 'filling it' })
    store.set({ dialog: null, rasterizePrompt: null })
    assert.equal(guardLayer(fakeDoc({ kind: 'smart', smart: { file: { ...file, linked: undefined } } }), { text: 'filling it' }), null)
    assert.equal(store.state.rasterizePrompt?.link, null)
    store.set({ dialog: null, rasterizePrompt: null })
  })

  test('the filter mask and smart filters do not ask', () => {
    store.set({ dialog: null, rasterizePrompt: null })
    assert.notEqual(guardLayer(fakeDoc({ kind: 'smart' }, { maskTarget: true }), { text: 'painting on it' }), null)
    assert.notEqual(guardLayer(fakeDoc({ kind: 'smart' }), { ...FULL, smartFilters: true }), null)
    assert.equal(store.state.dialog, null)
  })
})

describe('filter mask target', () => {
  test('a smart object with its filter mask targeted takes paint on channel filter_mask', () => {
    const doc = fakeDoc({ kind: 'smart', smart: { mask: { enabled: true, linked: false, default: 255, generation: 1 } } }, { maskTarget: true, filterMaskTarget: true })
    assert.equal(guardLayer(doc, { text: 'painting on it', locks: { verb: 'paint', refuse: [] } }), doc.activeLayer)
    assert.deepEqual(channelArg(doc), { channel: 'filter_mask' })
    assert.deepEqual(channelArg(fakeDoc({ kind: 'smart' }, { maskTarget: true })), { channel: 'mask' })
    store.set({ dialog: null, rasterizePrompt: null })
    assert.equal(guardLayer(fakeDoc({ kind: 'smart' }), { text: 'painting on it', locks: { verb: 'paint', refuse: [] } }), null)
    assert.equal(store.state.rasterizePrompt?.before, 'painting on it')
    store.set({ dialog: null, rasterizePrompt: null })
  })
})

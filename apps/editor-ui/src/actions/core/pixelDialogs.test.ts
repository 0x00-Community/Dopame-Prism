import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import type { DocumentSession } from '../../session/session.ts'
import { store, type AppState } from '../../state/store.ts'
import { openPixelDialog } from './pixelDialogs.ts'

function withLayer(kind: string, patch: Record<string, unknown> = {}): void {
  const layer = { id: 'L1', name: 'Layer', kind, visible: true }
  const doc = { id: 'd', activeLayer: layer, activeLayerId: 'L1', channelTarget: null, maskTarget: false, quickMask: null, ...patch } as unknown as DocumentSession
  store.set({ docs: [doc] as AppState['docs'], activeDoc: 'd', dialog: null, status: '', notice: null })
}

describe('openPixelDialog', () => {
  test('refuses a type layer before Match Color opens, with the Blur Gallery wording', () => {
    withLayer('text')
    openPixelDialog('matchColor')
    assert.equal(store.state.dialog, null)
    assert.equal(store.state.status, 'This type layer must be rasterized before using Match Color (Layer > Rasterize Type).')
    assert.equal(store.state.notice?.kind, 'refusal')
  })

  test('refuses shape and fill layers for filters and names the right rasterize command', () => {
    withLayer('shape')
    openPixelDialog('lensBlur')
    assert.equal(store.state.dialog, null)
    assert.equal(store.state.status, 'This shape layer must be rasterized before using Lens Blur (Layer > Rasterize Shape).')
    withLayer('fill')
    openPixelDialog('filterGallery')
    assert.equal(store.state.dialog, null)
    assert.equal(store.state.status, 'This fill layer must be rasterized before using Filter Gallery (Layer > Rasterize Fill Content).')
  })

  test('smart objects take filters as smart filters but not Apply Image', () => {
    withLayer('smart')
    openPixelDialog('oilPaint')
    assert.equal(store.state.dialog, 'oilPaint')
    withLayer('smart')
    openPixelDialog('applyImage')
    assert.equal(store.state.dialog, 'rasterizeSmart')
    assert.equal(store.state.rasterizePrompt?.before, 'using Apply Image')
    store.set({ dialog: null, rasterizePrompt: null })
  })

  test('pixel layers and layer masks open the dialog', () => {
    withLayer('pixel')
    openPixelDialog('matchColor')
    assert.equal(store.state.dialog, 'matchColor')
    withLayer('text', { maskTarget: true })
    openPixelDialog('reduceNoise')
    assert.equal(store.state.dialog, 'reduceNoise')
    store.set({ docs: [], activeDoc: null, dialog: null })
  })
})

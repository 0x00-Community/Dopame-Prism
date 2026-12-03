import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { guidePreviewOf } from './guides.ts'

describe('guide layout preview', () => {
  const guides = { h: [10, 20], v: [30] }
  const state = { guidePreview: { doc: 'a', guides } }

  test('belongs to the document the New Guide Layout dialog was opened on', () => {
    assert.equal(guidePreviewOf({ id: 'a' }, state), guides)
    assert.equal(guidePreviewOf({ id: 'b' }, state), null)
  })

  test('shows nothing without a document or a preview', () => {
    assert.equal(guidePreviewOf(null, state), null)
    assert.equal(guidePreviewOf({ id: 'a' }, { guidePreview: null }), null)
  })
})

import { test } from 'node:test'
import assert from 'node:assert/strict'
import { precisionSummary } from './precision.ts'

test('precisionSummary is empty without notes', () => {
  assert.equal(precisionSummary(undefined), null)
  assert.equal(precisionSummary([]), null)
})

test('precisionSummary lists each loss once', () => {
  const notes = [
    { op: 'filter.apply', when: '', loss: 'computed at 8 bits per channel' },
    { op: 'stroke.apply', when: '', loss: 'computed at 8 bits per channel' },
    { op: 'image.rotate', when: 'arbitrary angle', loss: 'resampled at 8 bits per channel' },
  ]
  assert.equal(precisionSummary(notes), '8-bit precision in a 16-bit document: computed at 8 bits per channel; resampled at 8 bits per channel')
})

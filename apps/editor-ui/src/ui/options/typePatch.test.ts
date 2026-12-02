import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { textPatch } from './typePatch.ts'

describe('textPatch', () => {
  const current = { family: 'Helvetica', style: 'Regular' } as const

  test('a font family change keeps the current style', () => {
    assert.deepEqual(textPatch({ family: 'Georgia' }, current, false), { font: '"Georgia"' })
    assert.deepEqual(textPatch({ style: 'Bold' }, current, false), { font: 'bold "Helvetica"' })
  })

  test('size also resets leading to auto, tracking passes through', () => {
    assert.deepEqual(textPatch({ size: 40 }, current, false), { size: 40, leading: 48 })
    assert.deepEqual(textPatch({ tracking: 50 }, current, false), { tracking: 50 })
  })

  test('justify applies to paragraph text only', () => {
    assert.deepEqual(textPatch({ align: 'left', justify: true }, current, false), { align: 'left' })
    assert.deepEqual(textPatch({ align: 'left', justify: true }, current, true), { align: 'left', justify: true })
  })
})

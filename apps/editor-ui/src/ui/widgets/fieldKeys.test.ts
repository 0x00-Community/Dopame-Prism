import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { fieldKeyAction } from './fieldKeys.ts'

describe('Free Transform option fields: Enter and Esc', () => {
  test('Enter after typing a new value applies it and keeps the transform open', () => {
    assert.equal(fieldKeyAction('Enter', '150', 150, 100), 'apply')
  })

  test('a second Enter, or Enter on an unchanged field, commits the transform', () => {
    assert.equal(fieldKeyAction('Enter', null, null, 150), 'submit')
    assert.equal(fieldKeyAction('Enter', '100', 100, 100), 'submit')
  })

  test('Enter on text that is not a number restores the field', () => {
    assert.equal(fieldKeyAction('Enter', 'abc', null, 100), 'revert')
  })

  test('Esc cancels the transform, typed or not', () => {
    assert.equal(fieldKeyAction('Escape', '150', 150, 100), 'cancel')
    assert.equal(fieldKeyAction('Escape', null, null, 100), 'cancel')
  })

  test('other keys are left to the field', () => {
    assert.equal(fieldKeyAction('Tab', '150', 150, 100), null)
    assert.equal(fieldKeyAction('a', null, null, 100), null)
  })

  test('a sequence: type, Enter, Enter applies once and then commits', () => {
    let value = 100
    let draft: string | null = '125'
    const steps: string[] = []
    for (let i = 0; i < 2; i++) {
      const action = fieldKeyAction('Enter', draft, draft === null ? null : Number(draft), value)
      steps.push(String(action))
      if (action === 'apply') value = Number(draft)
      draft = null
    }
    assert.deepEqual(steps, ['apply', 'submit'])
    assert.equal(value, 125)
  })
})

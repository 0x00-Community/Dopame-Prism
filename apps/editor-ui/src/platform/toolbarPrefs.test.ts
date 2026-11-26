import assert from 'node:assert/strict'
import { after, describe, test } from 'node:test'
import { loadToolMemory, saveToolMemory } from './toolbarPrefs.ts'

const items = new Map<string, string>()
const fake = {
  getItem: (k: string) => items.get(k) ?? null,
  setItem: (k: string, v: string) => void items.set(k, v),
  removeItem: (k: string) => void items.delete(k),
  clear: () => items.clear(),
  key: () => null,
  get length() {
    return items.size
  },
}
Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })

describe('tool memory', () => {
  after(() => {
    Reflect.deleteProperty(globalThis, 'localStorage')
  })

  test('tool options survive a save and load', () => {
    saveToolMemory({ tool: 'remove', options: { size: 120, spot: { type: 'proximity', sampleAll: true }, remove: { sampleAll: true, eachStroke: false } } })
    assert.deepEqual(loadToolMemory().options, { size: 120, spot: { type: 'proximity', sampleAll: true }, remove: { sampleAll: true, eachStroke: false } })
  })

  test('bad stored options are dropped one by one', () => {
    items.set('dopame.toolbar.memory', JSON.stringify({ tool: 'brush', options: { size: -4, spot: { type: 'smudge', sampleAll: true }, remove: { sampleAll: true, eachStroke: false } } }))
    assert.deepEqual(loadToolMemory(), { tool: 'brush', options: { remove: { sampleAll: true, eachStroke: false } } })
    items.set('dopame.toolbar.memory', JSON.stringify({ tool: 'brush', options: 'x' }))
    assert.deepEqual(loadToolMemory(), { tool: 'brush' })
  })
})

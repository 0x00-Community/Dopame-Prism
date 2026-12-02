import assert from 'node:assert/strict'
import { afterEach, describe, test } from 'node:test'
import { persisted } from './storage.ts'

const items = new Map<string, string>()
const fake = {
  getItem: (k: string) => items.get(k) ?? null,
  setItem: (k: string, v: string) => {
    if (v.length > 64) throw new Error('quota')
    items.set(k, v)
  },
}

const list = (v: unknown): string[] => (Array.isArray(v) ? v.filter((x): x is string => typeof x === 'string') : [])

describe('persisted', () => {
  afterEach(() => {
    items.clear()
    Reflect.deleteProperty(globalThis, 'localStorage')
  })

  test('without localStorage it loads the fallback and saves nothing', () => {
    const p = persisted('dopame.test', list, () => ['x'])
    assert.deepEqual(p.load(), ['x'])
    assert.equal(p.save(['y']), true)
  })

  test('a missing key, bad JSON or a throwing parser give the fallback', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    const p = persisted('dopame.test', list, () => ['fallback'])
    assert.deepEqual(p.load(), ['fallback'])
    items.set('dopame.test', '{oops')
    assert.deepEqual(p.load(), ['fallback'])
    items.set('dopame.test', '')
    assert.deepEqual(p.load(), ['fallback'])
    const strict = persisted('dopame.test', (v) => (v as { a: string[] }).a, () => ['fallback'])
    items.set('dopame.test', 'null')
    assert.deepEqual(strict.load(), ['fallback'])
  })

  test('the stored JSON goes through the parser and back under the same key', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    const p = persisted<string[], readonly string[]>('dopame.test', list, () => [], (v) => v.map((s) => s.toUpperCase()))
    assert.equal(p.save(['a', 'b']), true)
    assert.equal(items.get('dopame.test'), '["A","B"]')
    items.set('dopame.test', '["a",1,"b"]')
    assert.deepEqual(p.load(), ['a', 'b'])
  })

  test('a failed write reports false', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    assert.equal(persisted('dopame.test', list, () => []).save(['x'.repeat(80)]), false)
  })

  test('older keys are read only when the current key is absent', () => {
    Object.defineProperty(globalThis, 'localStorage', { value: fake, configurable: true })
    const p = persisted(['dopame.new', 'dopame.old'], list, () => ['none'])
    items.set('dopame.old', '["old"]')
    assert.deepEqual(p.load(), ['old'])
    items.set('dopame.new', '"not a list"')
    assert.deepEqual(p.load(), [])
    p.save(['n'])
    assert.equal(items.get('dopame.new'), '["n"]')
    assert.equal(items.get('dopame.old'), '["old"]')
  })
})

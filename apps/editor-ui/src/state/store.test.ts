import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import { readFileSync } from 'node:fs'
import { describe, test } from 'node:test'
import { store } from './store.ts'

const SNAPSHOT = new URL('./initialState.snapshot.json', import.meta.url)

function plain(value: unknown): unknown {
  if (value === undefined) return { $undefined: true }
  if (typeof value === 'function') return { $function: value.name }
  if (ArrayBuffer.isView(value)) {
    const bytes = new Uint8Array(value.buffer, value.byteOffset, value.byteLength)
    return { $typed: value.constructor.name, length: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex') }
  }
  if (Array.isArray(value)) return value.map(plain)
  if (value !== null && typeof value === 'object') {
    return Object.fromEntries(Object.keys(value).map((k) => [k, plain((value as Record<string, unknown>)[k])]))
  }
  return value
}

describe('store', () => {
  test('the initial state matches the snapshot field by field', () => {
    const now = plain(store.state) as Record<string, unknown>
    const want = JSON.parse(readFileSync(SNAPSHOT, 'utf8')) as Record<string, unknown>
    assert.deepEqual(Object.keys(now).sort(), Object.keys(want).sort())
    for (const key of Object.keys(want)) assert.deepStrictEqual(now[key], want[key], key)
  })
})

import assert from 'node:assert/strict'
import { afterEach, test } from 'node:test'
import type { DisplayBackend } from '../model/display.ts'
import type { Snapshot } from '../model/types.ts'
import { SessionHistory } from './history.ts'

const encoder = new TextEncoder()

function frame(result: unknown): Uint8Array {
  const json = encoder.encode(JSON.stringify({ ok: true, result }))
  const out = new Uint8Array(4 + json.byteLength)
  new DataView(out.buffer).setUint32(0, json.byteLength, true)
  out.set(json, 4)
  return out
}

const display = new Proxy({} as DisplayBackend, { get: (_t, key) => (key === 'then' ? undefined : () => Promise.resolve(0)) })
const snapshot: Snapshot = { schema_version: '1', document_id: 'D1', name: 'recovered', revision: 4, width: 4, height: 4, working_color_space: 'srgb', nodes: [] }
const note = { op: 'filter.apply', when: '', loss: 'computed at 8 bits per channel' }
const real = globalThis.fetch

afterEach(() => {
  globalThis.fetch = real
})

function answering(result: unknown): typeof fetch {
  return (async () => new Response(frame(result).buffer as ArrayBuffer)) as unknown as typeof fetch
}

test('a recovered history keeps the precision notes of the steps it no longer lists', async () => {
  const history = new SessionHistory({ id: 'D1', snapshot, display, changed: () => {} })
  globalThis.fetch = answering({ entries: [], cursor: 0, base_precision: [note] })
  await history.refresh()
  assert.deepEqual(history.basePrecision, [note])
  globalThis.fetch = answering({ entries: [], cursor: 0 })
  await history.refresh()
  assert.deepEqual(history.basePrecision, [])
})

import assert from 'node:assert/strict'
import { afterEach, beforeEach, describe, test } from 'node:test'
import type { DisplayBackend } from '../model/display.ts'
import type { Snapshot } from '../model/types.ts'
import { DEFAULT_HISTORY, HistoryConfig } from './historyConfig.ts'
import { DocumentSession } from './session.ts'

const decoder = new TextDecoder()
const encoder = new TextEncoder()

interface Sent {
  readonly method: string
  readonly payload: Record<string, unknown>
}

function frame(result: unknown): Uint8Array {
  const json = encoder.encode(JSON.stringify({ ok: true, result }))
  const out = new Uint8Array(4 + json.byteLength)
  new DataView(out.buffer).setUint32(0, json.byteLength, true)
  out.set(json, 4)
  return out
}

function worker(sent: Sent[], automatic: number): typeof fetch {
  return (async (_url: string, init: { body: Uint8Array }) => {
    const body = init.body
    const length = new DataView(body.buffer, body.byteOffset).getUint32(0, true)
    const envelope = JSON.parse(decoder.decode(body.subarray(4, 4 + length))) as Sent
    sent.push({ method: envelope.method, payload: envelope.payload })
    const result = envelope.method === 'history.configure' ? { automatic_budget_bytes: automatic } : envelope.method === 'history.list' ? { entries: [], cursor: 0 } : {}
    return new Response(frame(result).buffer as ArrayBuffer)
  }) as unknown as typeof fetch
}

const display = new Proxy({} as DisplayBackend, { get: (_t, key) => (key === 'then' ? undefined : () => Promise.resolve(0)) })

const snapshot: Snapshot = { schema_version: '1', document_id: 'D1', name: 'history', revision: 1, width: 4, height: 4, working_color_space: 'srgb', nodes: [] }

const configured = (sent: Sent[]) => sent.filter((s) => s.method === 'history.configure' && 'limit' in s.payload).map((s) => s.payload)

describe('history configuration injected per application', () => {
  const real = globalThis.fetch
  let sent: Sent[] = []
  beforeEach(() => {
    sent = []
  })
  afterEach(() => {
    globalThis.fetch = real
  })

  test('a session loads with the history configuration it was given', async () => {
    globalThis.fetch = worker(sent, 123)
    const history = new HistoryConfig({ limit: 7, budgetBytes: 3 * 2 ** 20 })
    const session = await DocumentSession.fromSnapshot({ display: () => display, history }, snapshot)
    assert.deepEqual(configured(sent), [{ limit: 7, budget_bytes: 3 * 2 ** 20 }])
    assert.equal(history.automaticBudget, 123)
    await history.apply({ limit: 9, budgetBytes: 0 })
    assert.deepEqual(history.settings, { limit: 9, budgetBytes: 0 })
    session.close(false)
  })

  test('another application still starts from the default of 50 states', async () => {
    globalThis.fetch = worker(sent, 0)
    const history = new HistoryConfig()
    assert.deepEqual(history.settings, DEFAULT_HISTORY)
    const session = await DocumentSession.fromSnapshot({ display: () => display, history }, snapshot)
    assert.deepEqual(configured(sent), [{ limit: 50, budget_bytes: 0 }])
    assert.equal(history.automaticBudget, 0)
    session.close(false)
  })
})

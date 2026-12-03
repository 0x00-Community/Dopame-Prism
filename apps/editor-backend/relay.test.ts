import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { relayReply } from './relay.ts'

describe('relayReply', () => {
  test('gives the page back its own request_id instead of the Backend id', () => {
    const reply = { protocol_version: '1.0', request_id: 'b12', trace_id: 't-1', ok: true, result: { revision: 4 }, worker_ms: 0.4 }
    const out = relayReply({ request_id: 'p7', method: 'edit.commit' }, reply)
    assert.equal(out.request_id, 'p7')
    assert.deepEqual({ ...out, request_id: 'b12' }, reply)
    assert.equal(reply.request_id, 'b12')
  })

  test('replaces a null request_id from a frame the worker could not parse', () => {
    const reply = { protocol_version: '1.0', request_id: null, ok: false, error: { code: 'INTERNAL_ERROR', message: 'x', retryable: false } }
    assert.equal(relayReply({ request_id: 'p3' }, reply).request_id, 'p3')
  })

  test('answers null when the page sent no request_id', () => {
    assert.equal(relayReply({ method: 'document.snapshot' }, { request_id: 'b1', ok: true }).request_id, null)
  })
})

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { op } from '../model/ops.ts'
import type { Snapshot } from '../model/types.ts'
import { CommitQueue, type QueueHost } from './queue.ts'
import type { ReceiptApplier } from './receipt.ts'

interface Sent {
  readonly method: string
  readonly key: string | undefined
  readonly payload: Record<string, unknown>
}

type Reply = { ok: true; result: unknown } | { ok: false; code: string; message: string }

type Answer = (sent: Sent) => Reply | Promise<Reply>

function frame(json: unknown): ArrayBuffer {
  const bytes = new TextEncoder().encode(JSON.stringify(json))
  const out = new Uint8Array(4 + bytes.byteLength)
  new DataView(out.buffer).setUint32(0, bytes.byteLength, true)
  out.set(bytes, 4)
  return out.buffer
}

function worker(answer: Answer): Sent[] {
  const sent: Sent[] = []
  globalThis.fetch = (async (_url: unknown, init?: { body?: Uint8Array }) => {
    const body = init!.body!
    const length = new DataView(body.buffer, body.byteOffset, body.byteLength).getUint32(0, true)
    const envelope = JSON.parse(new TextDecoder().decode(body.subarray(4, 4 + length))) as { method: string; idempotency_key?: string; payload: Record<string, unknown> }
    const one: Sent = { method: envelope.method, key: envelope.idempotency_key, payload: envelope.payload }
    sent.push(one)
    const reply = await answer(one)
    const json = reply.ok ? { ok: true, result: reply.result } : { ok: false, error: { code: reply.code, message: reply.message } }
    return { status: 200, headers: new Headers(), arrayBuffer: async () => frame(json) } as unknown as Response
  }) as typeof fetch
  return sent
}

const applier = { queueLocal: () => undefined, apply: async () => undefined } as unknown as ReceiptApplier

function queue(id: string, revision: number, channel: QueueHost['colorChannel'], open = () => true): CommitQueue {
  const host: QueueHost = { id, snapshot: { revision } as Snapshot, colorChannel: channel }
  return new CommitQueue(host, applier, () => {
    if (!open()) throw new Error('document closed')
  })
}

const dead = { ok: false as const, code: 'INTERNAL_ERROR', message: 'worker exited (signal SIGKILL)' }

describe('edits lost when the worker exits', () => {
  test('a channel-limited fill is sent again exactly as it was built, on the recovered document', async () => {
    let restarted = false
    const sent = worker((s) => {
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      return { ok: true, result: { transaction_id: (s.payload.transaction as { transaction_id: string }).transaction_id, revision: 8 } }
    })
    const old = queue('D1', 7, 'red')
    const fill = [op('fill.apply', 'L2', { color: [255, 0, 0, 255], rect: { x: 0, y: 0, w: 10, h: 10 } })]
    await assert.rejects(old.commit('Fill', fill, {}))
    const first = sent[0]!
    restarted = true
    const fresh = queue('D3', 7, null)
    const settled = await fresh.settleLost(old)
    assert.deepEqual(settled, [{ label: 'Fill', outcome: 'applied again' }])
    const resent = sent.find((s, i) => i > 0 && s.method === 'edit.commit')!
    assert.equal(resent.key, first.key)
    const before = first.payload.transaction as Record<string, unknown>
    const after = resent.payload.transaction as Record<string, unknown>
    assert.equal(after.channel, 'red')
    assert.equal(after.expected_revision, 7)
    assert.equal(after.document_id, 'D3')
    assert.deepEqual({ ...after, document_id: before.document_id }, before)
  })

  test('a Place backed by a lease is reported as not re-applied instead of being sent again', async () => {
    let restarted = false
    const sent = worker((s) => (!restarted ? dead : s.method === 'request.status' ? { ok: true, result: { status: 'unknown' } } : { ok: true, result: {} }))
    const old = queue('D1', 2, null)
    await assert.rejects(old.commit('Place Embedded', [op('image.place', '', { name: 'cat', x: 0, y: 0, index: 1, asset_id: 'A9' })], {}))
    restarted = true
    const settled = await queue('D2', 2, null).settleLost(old)
    assert.deepEqual(settled, [{ label: 'Place Embedded', outcome: 'not re-applied' }])
    assert.equal(sent.filter((s) => s.method === 'edit.commit').length, 1)
  })

  test('two queued edits behind the lost one are each reported, sent or not', async () => {
    let restarted = false
    let open = true
    let revision = 4
    worker((s) => {
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      const tx = s.payload.transaction as { transaction_id: string; expected_revision: number }
      if (tx.expected_revision !== revision) return { ok: false, code: 'REVISION_CONFLICT', message: `expected ${tx.expected_revision}, document is at ${revision}` }
      revision += 1
      return { ok: true, result: { transaction_id: tx.transaction_id, revision } }
    })
    const old = queue('D1', 4, null, () => open)
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [0, 0, 255, 255], rect: { x, y: 0, w: 4, h: 4 } })]
    const a = old.commit('Fill A', fill(0), {})
    const b = old.commit('Fill B', fill(4), {})
    await assert.rejects(a)
    await assert.rejects(b)
    open = false
    await assert.rejects(old.commit('Fill C', fill(8), {}))
    restarted = true
    const settled = await queue('D2', 4, null).settleLost(old)
    assert.deepEqual(settled, [
      { label: 'Fill A', outcome: 'applied again' },
      { label: 'Fill B', outcome: 'not applied' },
      { label: 'Fill C', outcome: 'not sent' },
    ])
  })

  test('an edit whose failure arrives after the hand-over begins is still reported', async () => {
    let restarted = false
    let revision = 4
    let delayed = false
    worker(async (s) => {
      const tx = s.payload.transaction as { transaction_id: string; expected_revision: number; label: string } | undefined
      if (s.method === 'edit.commit' && tx?.label === 'Fill B' && !delayed) {
        delayed = true
        await new Promise((resolve) => setTimeout(resolve, 60))
        return dead
      }
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      if (tx!.expected_revision !== revision) return { ok: false, code: 'REVISION_CONFLICT', message: 'moved on' }
      revision += 1
      return { ok: true, result: { transaction_id: tx!.transaction_id, revision } }
    })
    const old = queue('D1', 4, null)
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [9, 9, 9, 255], rect: { x, y: 0, w: 2, h: 2 } })]
    const a = old.commit('Fill A', fill(0), {})
    const b = old.commit('Fill B', fill(2), {})
    await assert.rejects(a)
    restarted = true
    const settled = await queue('D2', 4, null).settleLost(old)
    await assert.rejects(b)
    assert.deepEqual(settled, [
      { label: 'Fill A', outcome: 'applied again' },
      { label: 'Fill B', outcome: 'not applied' },
    ])
  })

  test('a lost edit the restarted worker reports in progress is waited for, not sent twice', async () => {
    let restarted = false
    let asked = 0
    const sent = worker((s) => {
      if (!restarted) return dead
      asked += 1
      return { ok: true, result: { status: asked < 3 ? 'in_progress' : 'committed' } }
    })
    const old = queue('D1', 1, null)
    await assert.rejects(old.commit('Fill', [op('fill.apply', 'L2', { color: [1, 2, 3, 255], rect: { x: 0, y: 0, w: 1, h: 1 } })], {}))
    restarted = true
    const settled = await queue('D2', 1, null).settleLost(old)
    assert.deepEqual(settled, [{ label: 'Fill', outcome: 'kept' }])
    assert.equal(sent.filter((s) => s.method === 'edit.commit').length, 1)
  })
})

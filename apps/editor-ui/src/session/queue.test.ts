import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { op } from '../model/ops.ts'
import type { Snapshot } from '../model/types.ts'
import { CommitQueue, type QueueHost, WaitingForRestart } from './queue.ts'
import { RpcError } from '../platform/rpc.ts'
import type { ReceiptApplier } from './receipt.ts'

interface Sent {
  readonly method: string
  readonly key: string | undefined
  readonly payload: Record<string, unknown>
  readonly raw: string
  readonly bin: Uint8Array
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
    const text = new TextDecoder().decode(body.subarray(4, 4 + length))
    const envelope = JSON.parse(text) as { method: string; idempotency_key?: string; payload: Record<string, unknown> }
    const raw = text.slice(text.indexOf('"payload":') + '"payload":'.length, -1)
    const one: Sent = { method: envelope.method, key: envelope.idempotency_key, payload: envelope.payload, raw, bin: body.slice(4 + length) }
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
    assert.equal(resent.raw, first.raw.replaceAll('"D1"', '"D3"'))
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

  test('two queued edits behind the lost one are applied after the restart, in order and on the new revision', async () => {
    let restarted = false
    let open = true
    let revision = 4
    const sent = worker((s) => {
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
    await assert.rejects(b, WaitingForRestart)
    open = false
    await assert.rejects(old.commit('Fill C', fill(8), {}), WaitingForRestart)
    // Nothing behind the lost edit went to the worker.
    assert.equal(sent.filter((s) => s.method === 'edit.commit').length, 1)
    restarted = true
    const host = { id: 'D2', snapshot: { revision: 4 } as Snapshot, colorChannel: null }
    const fresh = new CommitQueue(host, { queueLocal: () => undefined, apply: async (r: { revision: number }) => void (host.snapshot = { revision: r.revision } as Snapshot) } as unknown as ReceiptApplier, () => undefined)
    const settled = await fresh.settleLost(old)
    assert.deepEqual(settled, [
      { label: 'Fill A', outcome: 'applied again' },
      { label: 'Fill B', outcome: 'applied after restart' },
      { label: 'Fill C', outcome: 'applied after restart' },
    ])
    const commits = sent.filter((s) => s.method === 'edit.commit').slice(1)
    assert.deepEqual(commits.map((c) => (c.payload.transaction as { expected_revision: number }).expected_revision), [4, 5, 6])
    assert.equal(revision, 7)
  })

  test('edits waiting behind one that is not in the image are reported as blocked, never rebased', async () => {
    let restarted = false
    const sent = worker((s) => {
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'rejected' } }
      return { ok: true, result: {} }
    })
    const old = queue('D1', 4, null)
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [0, 9, 9, 255], rect: { x, y: 0, w: 4, h: 4 } })]
    const a = old.commit('Fill A', fill(0), {})
    const b = old.commit('Fill B', fill(4), {})
    await assert.rejects(a)
    await assert.rejects(b)
    restarted = true
    const settled = await queue('D2', 4, null).settleLost(old)
    assert.deepEqual(settled, [
      { label: 'Fill A', outcome: 'not applied' },
      { label: 'Fill B', outcome: 'blocked' },
    ])
    assert.equal(sent.filter((s) => s.method === 'edit.commit').length, 1)
  })

  test('a new edit on the recovered document waits until the interrupted ones are settled', async () => {
    let restarted = false
    let revision = 4
    const order: string[] = []
    worker(async (s) => {
      if (!restarted) return dead
      if (s.method === 'request.status') {
        await new Promise((resolve) => setTimeout(resolve, 20))
        return { ok: true, result: { status: 'unknown' } }
      }
      const tx = s.payload.transaction as { transaction_id: string; expected_revision: number; label: string }
      order.push(tx.label)
      if (tx.expected_revision !== revision) return { ok: false, code: 'REVISION_CONFLICT', message: 'moved on' }
      revision += 1
      return { ok: true, result: { transaction_id: tx.transaction_id, revision } }
    })
    const old = queue('D1', 4, null)
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [9, 9, 9, 255], rect: { x, y: 0, w: 2, h: 2 } })]
    await assert.rejects(old.commit('Fill A', fill(0), {}))
    restarted = true
    const host = { id: 'D2', snapshot: { revision: 4 } as Snapshot, colorChannel: null }
    const fresh = new CommitQueue(host, { queueLocal: () => undefined, apply: async (r: { revision: number }) => void (host.snapshot = { revision: r.revision } as Snapshot) } as unknown as ReceiptApplier, () => undefined)
    const settling = fresh.settleLost(old)
    const next = fresh.commit('Fill New', fill(6), {})
    assert.deepEqual(await settling, [{ label: 'Fill A', outcome: 'applied again' }])
    await next
    assert.deepEqual(order, ['Fill A', 'Fill New'])
  })

  test('a Place named by content uploads its file again and resends the same bytes', async () => {
    let restarted = false
    const file = new Blob([new Uint8Array([1, 2, 3, 4, 5])])
    const sha = 'ab'.repeat(32)
    const sent = worker((s) => {
      if (s.method === 'asset.begin') return { ok: true, result: { asset_id: 'A7', chunk_bytes: 8 << 20, chunks: 1 } }
      if (s.method === 'asset.chunk' || s.method === 'asset.release') return { ok: true, result: {} }
      if (s.method === 'asset.commit') return { ok: true, result: { asset_id: 'A7', name: '', mime: '', size: 5, sha256: sha } }
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      return { ok: true, result: { transaction_id: (s.payload.transaction as { transaction_id: string }).transaction_id, revision: 3 } }
    })
    const old = queue('D1', 2, null)
    const place = [op('image.place', '', { name: 'cat', x: 0, y: 0, index: 1, asset_sha256: sha, asset_size: 5 })]
    await assert.rejects(old.commit('Place Embedded', place, { sources: [{ sha256: sha, size: 5, file }] }))
    restarted = true
    const settled = await queue('D2', 2, null).settleLost(old)
    assert.deepEqual(settled, [{ label: 'Place Embedded', outcome: 'applied again' }])
    const commits = sent.filter((s) => s.method === 'edit.commit')
    assert.equal(commits.length, 2)
    assert.equal(commits[1]!.raw, commits[0]!.raw.replaceAll('"D1"', '"D2"'))
    assert.ok(sent.findIndex((s) => s.method === 'asset.commit') < sent.lastIndexOf(commits[1]!))
  })

  test('a Place whose file changed since is not sent again', async () => {
    let restarted = false
    const sha = 'cd'.repeat(32)
    const sent = worker((s) => {
      if (s.method === 'asset.begin') return { ok: true, result: { asset_id: 'A8', chunk_bytes: 8 << 20, chunks: 1 } }
      if (s.method === 'asset.chunk' || s.method === 'asset.release') return { ok: true, result: {} }
      if (s.method === 'asset.commit') return { ok: true, result: { asset_id: 'A8', name: '', mime: '', size: 5, sha256: 'ef'.repeat(32) } }
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      return { ok: true, result: {} }
    })
    const old = queue('D1', 2, null)
    const place = [op('image.place', '', { name: 'cat', x: 0, y: 0, index: 1, asset_sha256: sha, asset_size: 5 })]
    await assert.rejects(old.commit('Place Embedded', place, { sources: [{ sha256: sha, size: 5, file: new Blob([new Uint8Array(5)]) }] }))
    restarted = true
    const settled = await queue('D2', 2, null).settleLost(old)
    assert.deepEqual(settled, [{ label: 'Place Embedded', outcome: 'not applied' }])
    assert.equal(sent.filter((s) => s.method === 'edit.commit').length, 1)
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

  test('a Place waiting behind the lost edit uploads its file to the new worker before it is built', async () => {
    let restarted = false
    let revision = 2
    const sha = '12'.repeat(32)
    const sent = worker((s) => {
      if (s.method === 'asset.begin') return { ok: true, result: { asset_id: restarted ? 'B1' : 'A1', chunk_bytes: 8 << 20, chunks: 1 } }
      if (s.method === 'asset.chunk' || s.method === 'asset.release') return { ok: true, result: {} }
      if (s.method === 'asset.commit') return { ok: true, result: { asset_id: 'B1', name: '', mime: '', size: 5, sha256: sha } }
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      const tx = s.payload.transaction as { transaction_id: string; expected_revision: number }
      if (tx.expected_revision !== revision) return { ok: false, code: 'REVISION_CONFLICT', message: 'moved on' }
      revision += 1
      return { ok: true, result: { transaction_id: tx.transaction_id, revision } }
    })
    const old = queue('D1', 2, null)
    const fill = [op('fill.apply', 'L2', { color: [1, 1, 1, 255], rect: { x: 0, y: 0, w: 1, h: 1 } })]
    const place = [op('image.place', '', { name: 'cat', x: 0, y: 0, index: 1, asset_sha256: sha, asset_size: 5 })]
    const a = old.commit('Fill', fill, {})
    const b = old.commit('Place Embedded', place, { sources: [{ sha256: sha, size: 5, file: new Blob([new Uint8Array(5)]) }] })
    await assert.rejects(a)
    await assert.rejects(b, WaitingForRestart)
    restarted = true
    const host = { id: 'D2', snapshot: { revision: 2 } as Snapshot, colorChannel: null }
    const fresh = new CommitQueue(host, { queueLocal: () => undefined, apply: async (r: { revision: number }) => void (host.snapshot = { revision: r.revision } as Snapshot) } as unknown as ReceiptApplier, () => undefined)
    const settled = await fresh.settleLost(old)
    assert.deepEqual(settled, [
      { label: 'Fill', outcome: 'applied again' },
      { label: 'Place Embedded', outcome: 'applied after restart' },
    ])
    const lastPlace = sent.findLastIndex((s) => s.method === 'edit.commit')
    assert.ok(sent.findLastIndex((s) => s.method === 'asset.commit') < lastPlace)
  })

  test('a waiting edit keeps the channel it was made for', async () => {
    let restarted = false
    const sent = worker((s) => {
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'committed' } }
      return { ok: true, result: { transaction_id: (s.payload.transaction as { transaction_id: string }).transaction_id, revision: 9 } }
    })
    const old = queue('D1', 7, 'red')
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [255, 0, 0, 255], rect: { x, y: 0, w: 2, h: 2 } })]
    const a = old.commit('Fill A', fill(0), {})
    const b = old.commit('Fill B', fill(2), {})
    await assert.rejects(a)
    await assert.rejects(b, WaitingForRestart)
    restarted = true
    await queue('D2', 8, null).settleLost(old)
    const rebuilt = sent.filter((s) => s.method === 'edit.commit').at(-1)!.payload.transaction as Record<string, unknown>
    assert.equal(rebuilt.label, 'Fill B')
    assert.equal(rebuilt.channel, 'red')
  })

  test('an edit that reaches the old queue after the hand-over is refused, not kept where nobody reads it', async () => {
    let restarted = false
    worker((s) => (!restarted ? dead : s.method === 'request.status' ? { ok: true, result: { status: 'committed' } } : { ok: true, result: {} }))
    const old = queue('D1', 1, null)
    await assert.rejects(old.commit('Fill', [op('fill.apply', 'L2', { color: [1, 2, 3, 255], rect: { x: 0, y: 0, w: 1, h: 1 } })], {}))
    restarted = true
    await queue('D2', 1, null).settleLost(old)
    await assert.rejects(old.commit('Late', [], {}), (e: unknown) => e instanceof Error && !(e instanceof WaitingForRestart) && /restarted; do it again/.test(e.message))
  })

  test('a transport failure after the re-send is reported as unconfirmed, not as not applied', async () => {
    let restarted = false
    let resent = 0
    worker((s) => {
      if (!restarted) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      resent += 1
      throw new TypeError('network error')
    })
    const old = queue('D1', 1, null)
    await assert.rejects(old.commit('Fill', [op('fill.apply', 'L2', { color: [1, 2, 3, 255], rect: { x: 0, y: 0, w: 1, h: 1 } })], {}))
    restarted = true
    const settled = await queue('D2', 1, null).settleLost(old)
    assert.equal(resent, 1)
    assert.deepEqual(settled, [{ label: 'Fill', outcome: 'lost' }])
  })

  test('a second worker exit while the interrupted edits are settled leaves them, unchanged, for the next restart', async () => {
    // Worker 1 dies on the first commit; worker 2 dies on the first status question; worker 3 answers.
    let life = 1
    let revision = 4
    const sent = worker((s) => {
      if (life < 3) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      const tx = s.payload.transaction as { transaction_id: string; expected_revision: number }
      if (tx.expected_revision !== revision) return { ok: false, code: 'REVISION_CONFLICT', message: 'moved on' }
      revision += 1
      return { ok: true, result: { transaction_id: tx.transaction_id, revision } }
    })
    const old = queue('D1', 4, null)
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [0, 80, 255, 255], rect: { x, y: 0, w: 4, h: 4 } })]
    const a = old.commit('Fill A', fill(0), {})
    const b = old.commit('Fill B', fill(4), {})
    await assert.rejects(a)
    await assert.rejects(b, WaitingForRestart)
    const first = sent.find((s) => s.method === 'edit.commit')!
    life = 2
    const middle = queue('D2', 4, null)
    assert.deepEqual(await middle.settleLost(old), [])
    // An edit made on the recovered document meanwhile waits behind the interrupted ones.
    const c = middle.commit('Fill C', fill(8), {})
    await assert.rejects(c, WaitingForRestart)
    assert.equal(sent.filter((s) => s.method === 'edit.commit').length, 1)
    life = 3
    const host = { id: 'D3', snapshot: { revision: 4 } as Snapshot, colorChannel: null }
    const last = new CommitQueue(host, { queueLocal: () => undefined, apply: async (r: { revision: number }) => void (host.snapshot = { revision: r.revision } as Snapshot) } as unknown as ReceiptApplier, () => undefined)
    assert.deepEqual(await last.settleLost(middle), [
      { label: 'Fill A', outcome: 'applied again' },
      { label: 'Fill B', outcome: 'applied after restart' },
      { label: 'Fill C', outcome: 'applied after restart' },
    ])
    const commits = sent.filter((s) => s.method === 'edit.commit')
    assert.equal(commits.length, 4)
    assert.equal(commits[1]!.key, first.key)
    assert.equal(commits[1]!.raw, first.raw.replaceAll('"D1"', '"D3"'))
    assert.equal(revision, 7)
  })

  test('a waiting edit the worker committed but whose receipt meets a second exit is settled by its key, never sent again', async () => {
    let life = 1
    let applied = 0
    const statuses: string[] = []
    const sent = worker((s) => {
      if (life === 1) return dead
      if (s.method === 'request.status') {
        statuses.push(s.payload.idempotency_key as string)
        return { ok: true, result: { status: 'committed' } }
      }
      applied += 1
      return { ok: true, result: { transaction_id: (s.payload.transaction as { transaction_id: string }).transaction_id, revision: 6 } }
    })
    const old = queue('D1', 4, null)
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [10, 20, 30, 255], rect: { x, y: 0, w: 4, h: 4 } })]
    const a = old.commit('Fill A', fill(0), {})
    const b = old.commit('Fill B', fill(4), {})
    await assert.rejects(a)
    await assert.rejects(b, WaitingForRestart)
    life = 2
    // B is committed by worker 2, which exits while its receipt is applied.
    const exiting = { queueLocal: () => undefined, apply: async () => { throw new RpcError('INTERNAL_ERROR', 'worker exited (signal SIGKILL)') } } as unknown as ReceiptApplier
    const middle = new CommitQueue({ id: 'D2', snapshot: { revision: 5 } as Snapshot, colorChannel: null }, exiting, () => undefined)
    assert.deepEqual(await middle.settleLost(old), [{ label: 'Fill A', outcome: 'kept' }])
    assert.equal(applied, 1)
    const bSend = sent.filter((s) => s.method === 'edit.commit')[1]!
    life = 3
    assert.deepEqual(await queue('D3', 6, null).settleLost(middle), [{ label: 'Fill B', outcome: 'kept' }])
    assert.equal(statuses.at(-1), bSend.key)
    assert.equal(applied, 1)
  })

  test('a re-send that the next worker answers with an unknown document waits for the next restart instead of being dropped', async () => {
    let life = 1
    const sent = worker((s) => {
      if (life === 1) return dead
      if (s.method === 'request.status') return { ok: true, result: { status: 'unknown' } }
      // Worker 2 died between the status answer and the re-send; worker 3 does not know D2 yet.
      if (life === 2) return { ok: false, code: 'NOT_FOUND', message: 'document D2 not found' }
      return { ok: true, result: { transaction_id: (s.payload.transaction as { transaction_id: string }).transaction_id, revision: 5 } }
    })
    const old = queue('D1', 4, null)
    const a = old.commit('Fill A', [op('fill.apply', 'L2', { color: [1, 2, 3, 255], rect: { x: 0, y: 0, w: 4, h: 4 } })], {})
    await assert.rejects(a)
    const first = sent[0]!
    life = 2
    const middle = queue('D2', 4, null)
    assert.deepEqual(await middle.settleLost(old), [])
    life = 3
    assert.deepEqual(await queue('D3', 4, null).settleLost(middle), [{ label: 'Fill A', outcome: 'applied again' }])
    const commits = sent.filter((s) => s.method === 'edit.commit')
    assert.equal(commits.at(-1)!.key, first.key)
  })

  test('a waiting edit whose send meets a second exit is settled after the next restart by its key, never twice', async () => {
    let life = 1
    let applied = 0
    const statuses: string[] = []
    const sent = worker((s) => {
      if (life === 1) return dead
      if (s.method === 'request.status') {
        const key = s.payload.idempotency_key as string
        statuses.push(key)
        return { ok: true, result: { status: key === firstKey ? 'committed' : life === 3 ? 'committed' : 'unknown' } }
      }
      if (life === 2) {
        life = 2.5
        return dead
      }
      applied += 1
      return { ok: true, result: { transaction_id: (s.payload.transaction as { transaction_id: string }).transaction_id, revision: 6 } }
    })
    let firstKey = ''
    const old = queue('D1', 4, null)
    const fill = (x: number) => [op('fill.apply', 'L2', { color: [70, 80, 90, 255], rect: { x, y: 0, w: 4, h: 4 } })]
    const a = old.commit('Fill A', fill(0), {})
    const b = old.commit('Fill B', fill(4), {})
    await assert.rejects(a)
    await assert.rejects(b, WaitingForRestart)
    firstKey = sent[0]!.key!
    life = 2
    const middle = queue('D2', 5, null)
    // A is in the image; B is built and sent on the recovered document, and the worker exits under it.
    assert.deepEqual(await middle.settleLost(old), [{ label: 'Fill A', outcome: 'kept' }])
    const bSend = sent.filter((s) => s.method === 'edit.commit')[1]!
    life = 3
    // The next worker has B under the key it was sent with: kept, not built and sent a third time.
    assert.deepEqual(await queue('D3', 5, null).settleLost(middle), [{ label: 'Fill B', outcome: 'kept' }])
    assert.equal(statuses.at(-1), bSend.key)
    assert.equal(applied, 0)
    assert.equal(sent.filter((s) => s.method === 'edit.commit').length, 2)
  })
})

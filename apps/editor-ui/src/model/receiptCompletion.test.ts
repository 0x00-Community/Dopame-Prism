import assert from 'node:assert/strict'
import { test } from 'node:test'
import { completeReceipt } from './receiptCompletion.ts'
import type { Receipt, Snapshot } from './types.ts'

const snapshot = { revision: 7, width: 10, height: 10, nodes: [] } as unknown as Snapshot

test('a committed change answered with only its receipt is completed from a fresh snapshot and marked for a full reload', async () => {
  let reads = 0
  const r = await completeReceipt({ transaction_id: 'tx', revision: 7, journal_id: 'D1', committed: true, partial: true }, async () => {
    reads += 1
    return snapshot
  })
  assert.equal(reads, 1)
  assert.equal(r.snapshot, snapshot)
  assert.equal(r.partial, true)
  assert.equal(r.revision, 7)
  assert.equal(r.journal_id, 'D1')
  assert.deepEqual(r.affected.rects, [])
  assert.equal(r.affected.structure, true)
})

test('a full receipt is passed through without reading the snapshot', async () => {
  const full = { transaction_id: 'tx', revision: 3, affected: { objects: [], created: [], deleted: [], structure: false, rects: [] }, snapshot } as Receipt
  const r = await completeReceipt(full, async () => {
    throw new Error('not expected to read')
  })
  assert.equal(r, full)
})

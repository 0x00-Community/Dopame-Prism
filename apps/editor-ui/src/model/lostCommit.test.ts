import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { leaseBacked, settledText, settleLostCommit, STATUS_POLLS, type RequestStatus, type RetryResult } from './lostCommit.ts'

function ports(statuses: RequestStatus | Error | RequestStatus[], retry: Error | RetryResult = 'applied') {
  const log = { retries: 0, waits: 0, asked: 0 }
  const queue = Array.isArray(statuses) ? [...statuses] : null
  return {
    log,
    ports: {
      status: async (): Promise<RequestStatus> => {
        log.asked += 1
        if (statuses instanceof Error) throw statuses
        if (queue) return queue.length > 1 ? queue.shift()! : queue[0]!
        return statuses as RequestStatus
      },
      retry: async () => {
        log.retries += 1
        if (retry instanceof Error) throw retry
        return retry
      },
      wait: async () => {
        log.waits += 1
      },
    },
  }
}

describe('settleLostCommit', () => {
  test('a commit the restarted worker already has is kept and not sent again', async () => {
    const h = ports('committed')
    assert.equal(await settleLostCommit(h.ports), 'kept')
    assert.equal(h.log.retries, 0)
  })

  test('a commit the worker never recorded is sent once more with its key', async () => {
    const h = ports('unknown')
    assert.equal(await settleLostCommit(h.ports), 'applied again')
    assert.equal(h.log.retries, 1)
  })

  test('a rejected commit is not sent again', async () => {
    const h = ports('rejected')
    assert.equal(await settleLostCommit(h.ports), 'not applied')
    assert.equal(h.log.retries, 0)
  })

  test('a status or retry failure reports the edit as lost', async () => {
    assert.equal(await settleLostCommit(ports(new Error('gone')).ports), 'lost')
    const h = ports('unknown', new Error('INTERNAL_ERROR'))
    assert.equal(await settleLostCommit(h.ports), 'lost')
    assert.equal(h.log.retries, 1)
  })

  test('a worker exit while settling is not an outcome: the edit is settled after the next restart', async () => {
    const exited = (e: unknown) => e instanceof Error && e.message === 'worker exited'
    const asking = ports(new Error('worker exited'))
    assert.equal(await settleLostCommit({ ...asking.ports, exited }), 'interrupted')
    const resending = ports('unknown', new Error('worker exited'))
    assert.equal(await settleLostCommit({ ...resending.ports, exited }), 'interrupted')
    assert.equal(resending.log.retries, 1)
    assert.equal(await settleLostCommit({ ...ports(new Error('gone')).ports, exited }), 'lost')
  })

  test('a retry the worker refuses is reported as not applied', async () => {
    assert.equal(await settleLostCommit(ports('unknown', 'refused').ports), 'not applied')
  })

  test('in progress is not an answer: the status is asked again until it settles', async () => {
    const h = ports(['in_progress', 'in_progress', 'committed'])
    assert.equal(await settleLostCommit(h.ports), 'kept')
    assert.equal(h.log.asked, 3)
    assert.equal(h.log.waits, 2)
    assert.equal(h.log.retries, 0)
    const stuck = ports('in_progress')
    assert.equal(await settleLostCommit(stuck.ports), 'unconfirmed')
    assert.equal(stuck.log.asked, STATUS_POLLS + 1)
    assert.equal(stuck.log.retries, 0)
  })

  test('an outcome the worker could not settle is never sent again', async () => {
    const h = ports('uncertain')
    assert.equal(await settleLostCommit(h.ports), 'unconfirmed')
    assert.equal(h.log.retries, 0)
  })

  test('a lease-backed edit is never sent again, and a queued edit that was never sent is reported', async () => {
    const lease = ports('unknown')
    assert.equal(await settleLostCommit(lease.ports, { sent: true, resend: false }), 'not re-applied')
    assert.equal(lease.log.retries, 0)
    const queued = ports('unknown')
    assert.equal(await settleLostCommit(queued.ports, { sent: false, resend: true }), 'not sent')
    assert.equal(queued.log.asked, 0)
  })

  test('an edit that names an asset lease anywhere in its arguments is lease-backed', () => {
    assert.equal(leaseBacked([{ args: { name: 'a', asset_id: 'A1' } }]), true)
    assert.equal(leaseBacked([{ args: { layers: [{ source: { asset_id: 'A2' } }] } }]), true)
    assert.equal(leaseBacked([{ args: { color: [1, 2, 3, 255] } }]), false)
    assert.equal(leaseBacked([{ args: { name: 'a', asset_sha256: 'ab', asset_size: 4 } }]), false)
  })

  test('each settled edit is named in the recovery notice', () => {
    const text = settledText([
      { label: 'Fill', outcome: 'applied again' },
      { label: 'Place Embedded', outcome: 'not re-applied' },
      { label: 'Brush', outcome: 'not sent' },
      { label: 'Levels', outcome: 'applied after restart' },
      { label: 'Curves', outcome: 'blocked' },
    ])
    assert.ok(text.startsWith('“Fill” was applied again; “Place Embedded” was not applied again because'))
    assert.ok(text.includes('“Brush” was waiting and was not applied; do it again'))
    assert.ok(text.includes('“Levels”, which was waiting, was applied after the restart'))
    assert.ok(text.endsWith('“Curves” was waiting behind an edit that is not in the image, so it was not applied; do it again'))
  })
})

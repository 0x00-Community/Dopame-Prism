import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { settleLostCommit, type RequestStatus } from './lostCommit.ts'

function ports(status: RequestStatus | Error, retry: Error | null = null) {
  const log = { retries: 0 }
  return {
    log,
    ports: {
      status: async () => {
        if (status instanceof Error) throw status
        return status
      },
      retry: async () => {
        log.retries += 1
        if (retry) throw retry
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
    const h = ports('unknown', new Error('REVISION_CONFLICT'))
    assert.equal(await settleLostCommit(h.ports), 'lost')
    assert.equal(h.log.retries, 1)
  })
})

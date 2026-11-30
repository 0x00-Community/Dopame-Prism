import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { runSliced, type SliceScheduler } from './slices.ts'

function* counting(n: number, log: number[]): Generator<void, number, void> {
  for (let i = 0; i < n; i++) {
    log.push(i)
    yield
  }
  return n
}

function manual(): { schedule: SliceScheduler; pending: Array<() => void> } {
  const pending: Array<() => void> = []
  return {
    pending,
    schedule: (run) => {
      pending.push(run)
      return () => {
        const i = pending.indexOf(run)
        if (i >= 0) pending.splice(i, 1)
      }
    },
  }
}

describe('runSliced', () => {
  test('runs steps a budget at a time, one slice per scheduled call', () => {
    const log: number[] = []
    const results: number[] = []
    const { schedule, pending } = manual()
    let clock = 0
    runSliced(counting(5, log), (v) => results.push(v), 2, schedule, () => clock++)
    assert.equal(log.length, 0)
    pending.shift()!()
    assert.ok(log.length > 0 && log.length < 5)
    while (pending.length) pending.shift()!()
    assert.deepEqual(log, [0, 1, 2, 3, 4])
    assert.deepEqual(results, [5])
  })

  test('cancel stops the steps and never calls done', () => {
    const log: number[] = []
    const results: number[] = []
    const { schedule, pending } = manual()
    let clock = 0
    const run = runSliced(counting(100, log), (v) => results.push(v), 2, schedule, () => clock++)
    pending.shift()!()
    const seen = log.length
    run.cancel()
    assert.equal(pending.length, 0)
    assert.equal(log.length, seen)
    assert.deepEqual(results, [])
  })
})

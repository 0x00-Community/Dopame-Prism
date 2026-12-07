import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { RecoveryRuns } from './recoveryRuns.ts'

function gate(): { wait: Promise<void>; open: () => void } {
  let open = (): void => undefined
  const wait = new Promise<void>((resolve) => {
    open = resolve
  })
  return { wait, open }
}

describe('RecoveryRuns', () => {
  test('a loss while a pass runs makes one more pass after it, which is not the first', async () => {
    const gates = [gate(), gate()]
    const passes: boolean[] = []
    const runs = new RecoveryRuns(async (first) => {
      passes.push(first)
      await gates[passes.length - 1]!.wait
    })
    const done = runs.request()
    await Promise.resolve()
    assert.equal(runs.request(), done)
    assert.equal(runs.pending, true)
    assert.equal(runs.request(), done)
    gates[0]!.open()
    await new Promise((resolve) => setTimeout(resolve, 0))
    assert.deepEqual(passes, [true, false])
    assert.equal(runs.pending, false)
    gates[1]!.open()
    await done
    assert.deepEqual(passes, [true, false])
  })

  test('a loss after the passes ended starts a new run from the first pass', async () => {
    const passes: boolean[] = []
    const runs = new RecoveryRuns(async (first) => {
      passes.push(first)
    })
    await runs.request()
    await runs.request()
    assert.deepEqual(passes, [true, true])
  })

  test('a pass that throws does not stop the pass a later loss asked for', async () => {
    const passes: boolean[] = []
    let runs: RecoveryRuns | null = null
    runs = new RecoveryRuns(async (first) => {
      passes.push(first)
      if (first) {
        void runs!.request()
        throw new Error('worker exited')
      }
    })
    await runs.request()
    assert.deepEqual(passes, [true, false])
  })
})

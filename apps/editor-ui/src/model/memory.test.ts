import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { formatBytes, historyMemoryLine, sumHistoryMemory, type HistoryMemory } from './memory.ts'

const sp = (text: string): string => text.replace(/ (MiB|GiB)/g, '\u00a0$1')

const memory = (history: number, budget: number, snapshots = 0): HistoryMemory => ({
  history_bytes: history,
  budget_bytes: budget,
  budget_from: 'automatic',
  snapshot_bytes: snapshots,
  document_bytes: 0,
  physical_bytes: 16 * 2 ** 30,
})

describe('formatBytes', () => {
  test('binary units with one decimal below 10 MiB and for GiB', () => {
    assert.equal(formatBytes(0), sp('0 MiB'))
    assert.equal(formatBytes(256 * 1024), sp('0.3 MiB'))
    assert.equal(formatBytes(412 * 2 ** 20), sp('412 MiB'))
    assert.equal(formatBytes(2 * 2 ** 30), sp('2.0 GiB'))
    assert.equal(formatBytes(1.25 * 2 ** 30), sp('1.3 GiB'))
  })
})

describe('historyMemoryLine', () => {
  test('states the bytes and the budget, and says when the newest step overruns it', () => {
    assert.equal(historyMemoryLine(memory(412 * 2 ** 20, 2 * 2 ** 30)), sp('History: 412 MiB of 2.0 GiB'))
    assert.equal(historyMemoryLine(memory(3 * 2 ** 20, 2 ** 20)), sp('History: 3.0 MiB of 1.0 MiB (over budget: the newest step is kept)'))
  })

  test('sums documents', () => {
    assert.deepEqual(sumHistoryMemory([memory(5, 10, 1), memory(7, 10, 2)]), { history: 12, snapshots: 3 })
  })
})

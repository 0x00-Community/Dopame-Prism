import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { openedHistory, type Precheck, type SaveChoice } from '../../model/saveFlow.ts'
import type { CompatReport } from '../../model/types.ts'
import { runSave, type SaveFlowInput } from './saveFlow.ts'

interface Asset {
  readonly size: number
  readonly sha256: string
  readonly export_report?: CompatReport
}

const lossy: CompatReport = { preserved: [], degraded: ["layer 'Title': Photoshop data not written because the layer changed since it was opened (TySh)"], lost: [] }

function harness(choice: SaveChoice | null, report: CompatReport | undefined, copy: string | null = 'copy.psd') {
  const log = { encodes: 0, asks: [] as Precheck[], writes: [] as Array<{ handle: string; asset: Asset }>, released: [] as Asset[], picks: 0 }
  const asset: Asset = { size: 10, sha256: 'abc', ...(report ? { export_report: report } : {}) }
  const ports = {
    encode: async () => {
      log.encodes += 1
      return asset
    },
    ask: async (p: Precheck) => {
      log.asks.push(p)
      if (!choice) throw new Error('not expected to ask')
      return choice
    },
    pickCopy: async () => {
      log.picks += 1
      return copy
    },
    write: async (handle: string, a: Asset) => {
      log.writes.push({ handle, asset: a })
    },
    release: (a: Asset) => {
      log.released.push(a)
    },
  }
  return { log, asset, ports }
}

const original: SaveFlowInput<string> = { target: 'opened.psd', overwritesOriginal: 'yes', sameTargetAsLastSave: false, history: openedHistory({ preserved: [], degraded: ['smart object linked'], lost: [] }) }

describe('runSave', () => {
  test('Cancel writes nothing and releases the prechecked asset', async () => {
    const h = harness('cancel', lossy)
    const out = await runSave(original, h.ports)
    assert.equal(out.kind, 'cancelled')
    assert.equal(h.log.writes.length, 0)
    assert.equal(h.log.encodes, 1)
    assert.deepEqual(h.log.released, [h.asset])
    assert.deepEqual(h.log.asks[0]?.unverified, ['smart object linked'])
  })

  test('Replace writes the prechecked asset exactly once to the target and remembers what was accepted', async () => {
    const h = harness('save', lossy)
    const out = await runSave(original, h.ports)
    assert.equal(h.log.writes.length, 1)
    assert.equal(h.log.writes[0]?.handle, 'opened.psd')
    assert.equal(h.log.writes[0]?.asset, h.asset)
    assert.equal(h.log.encodes, 1)
    assert.ok(out.kind === 'saved' && out.asked)
    assert.ok(out.kind === 'saved' && !out.history.originalIntact)
    assert.deepEqual(out.kind === 'saved' ? out.history.accepted : null, [...lossy.degraded, 'smart object linked'])
  })

  test('a repeated save with nothing new writes once without asking', async () => {
    const first = harness('save', lossy)
    const saved = await runSave(original, first.ports)
    assert.equal(saved.kind, 'saved')
    const h = harness(null, lossy)
    const out = await runSave({ ...original, sameTargetAsLastSave: true, history: saved.kind === 'saved' ? saved.history : original.history }, h.ports)
    assert.equal(h.log.asks.length, 0)
    assert.equal(h.log.writes.length, 1)
    assert.ok(out.kind === 'saved' && !out.asked)
  })

  test('Save a Copy writes the same asset once to the copy and leaves the target alone', async () => {
    const h = harness('copy', lossy)
    const out = await runSave(original, h.ports)
    assert.equal(out.kind, 'copied')
    assert.deepEqual(h.log.writes.map((w) => w.handle), ['copy.psd'])
    assert.equal(h.log.writes[0]?.asset, h.asset)
    assert.equal(h.log.encodes, 1)
  })

  test('cancelling the copy picker writes nothing', async () => {
    const h = harness('copy', lossy, null)
    const out = await runSave(original, h.ports)
    assert.equal(out.kind, 'cancelled')
    assert.equal(h.log.picks, 1)
    assert.equal(h.log.writes.length, 0)
    assert.equal(h.log.released.length, 1)
  })

  test('a clean first save to a new file writes once without asking', async () => {
    const h = harness(null, { preserved: [], degraded: [], lost: [] })
    const out = await runSave({ target: 'new.psb', overwritesOriginal: 'no', sameTargetAsLastSave: false, history: openedHistory(null) }, h.ports)
    assert.equal(out.kind, 'saved')
    assert.deepEqual(h.log.writes.map((w) => w.handle), ['new.psb'])
  })

  test('a failed write still releases the asset and reports the error', async () => {
    const h = harness('save', lossy)
    const ports = { ...h.ports, write: async () => Promise.reject(new Error('disk full')) }
    await assert.rejects(runSave(original, ports), /disk full/)
    assert.equal(h.log.released.length, 1)
  })
})

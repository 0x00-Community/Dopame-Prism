import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { openedHistory, type SaveChoice, type TargetFacts } from '../../model/saveFlow.ts'
import type { CompatReport } from '../../model/types.ts'
import { runSave, type SaveFlowInput, type SaveQuestion } from './saveFlow.ts'

interface Asset {
  readonly size: number
  readonly sha256: string
  readonly export_report?: CompatReport
}

const lossy: CompatReport = { preserved: [], degraded: ["layer 'Title': Photoshop data not written because the layer changed since it was opened (TySh)"], lost: [] }
const clean: CompatReport = { preserved: [], degraded: [], lost: [] }

const ORIGINAL: TargetFacts = { original: 'yes', own: 'yes', lastSave: false }
const NAMED: TargetFacts = { original: 'maybe', own: 'maybe', lastSave: false }
const ELSEWHERE: TargetFacts = { original: 'no', own: 'no', lastSave: false }
const FACTS: Readonly<Record<string, TargetFacts>> = { 'opened.psd': ORIGINAL, 'opened copy.psd': ELSEWHERE, 'copy.psd': ELSEWHERE, 'new.psb': ELSEWHERE, 'same-name.psd': NAMED, 'out.png': ELSEWHERE }

function harness(choices: readonly SaveChoice[], report: CompatReport | undefined, picks: readonly (string | null)[] = ['copy.psd']) {
  const log = { encodes: 0, asks: [] as SaveQuestion<string>[], writes: [] as Array<{ handle: string; asset: Asset }>, released: [] as Asset[], picks: 0 }
  const asset: Asset = { size: 10, sha256: 'abc', ...(report ? { export_report: report } : {}) }
  const ports = {
    encode: async () => {
      log.encodes += 1
      return asset
    },
    identify: async (target: string) => FACTS[target] ?? ELSEWHERE,
    ask: async (q: SaveQuestion<string>) => {
      const choice = choices[log.asks.length]
      log.asks.push(q)
      if (!choice) throw new Error(`not expected to ask about ${q.target}`)
      return choice
    },
    pickCopy: async () => picks[log.picks++] ?? null,
    write: async (handle: string, a: Asset) => {
      log.writes.push({ handle, asset: a })
    },
    release: (a: Asset) => {
      log.released.push(a)
    },
  }
  return { log, asset, ports }
}

const history = openedHistory({ preserved: [], degraded: ['smart object linked'], lost: [] })
const original: SaveFlowInput<string> = { target: 'opened.psd', kind: 'save', history }
const exported = (target: string): SaveFlowInput<string> => ({ target, kind: 'copy', history })

describe('runSave', () => {
  test('Cancel writes nothing and releases the prechecked asset', async () => {
    const h = harness(['cancel'], lossy)
    const out = await runSave(original, h.ports)
    assert.equal(out.kind, 'cancelled')
    assert.equal(h.log.writes.length, 0)
    assert.equal(h.log.encodes, 1)
    assert.deepEqual(h.log.released, [h.asset])
    assert.deepEqual(h.log.asks[0]?.precheck.unverified, ['smart object linked'])
  })

  test('Replace writes the prechecked asset exactly once to the target and remembers what was accepted', async () => {
    const h = harness(['save'], lossy)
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
    const first = harness(['save'], lossy)
    const saved = await runSave(original, first.ports)
    assert.equal(saved.kind, 'saved')
    const h = harness([], lossy)
    const again = { ...h.ports, identify: async () => ({ ...ORIGINAL, lastSave: true }) }
    const out = await runSave({ ...original, history: saved.kind === 'saved' ? saved.history : original.history }, again)
    assert.equal(h.log.asks.length, 0)
    assert.equal(h.log.writes.length, 1)
    assert.ok(out.kind === 'saved' && !out.asked)
  })

  test('Save a Copy writes the same asset once to the copy and leaves the target alone', async () => {
    const h = harness(['copy'], lossy)
    const out = await runSave(original, h.ports)
    assert.equal(out.kind, 'copied')
    assert.deepEqual(h.log.writes.map((w) => w.handle), ['copy.psd'])
    assert.equal(h.log.writes[0]?.asset, h.asset)
    assert.equal(h.log.encodes, 1)
    assert.equal(h.log.asks.length, 1)
  })

  test('cancelling the copy picker writes nothing', async () => {
    const h = harness(['copy'], lossy, [null])
    const out = await runSave(original, h.ports)
    assert.equal(out.kind, 'cancelled')
    assert.equal(h.log.picks, 1)
    assert.equal(h.log.writes.length, 0)
    assert.equal(h.log.released.length, 1)
  })

  test('a copy picked back onto the opened file asks again before replacing it', async () => {
    const h = harness(['copy', 'cancel'], lossy, ['opened.psd'])
    const out = await runSave({ ...original, target: 'new.psb' }, h.ports)
    assert.equal(out.kind, 'cancelled')
    assert.equal(h.log.writes.length, 0)
    assert.deepEqual(h.log.asks.map((q) => [q.target, q.kind, q.replaces]), [['new.psb', 'save', 'no'], ['opened.psd', 'copy', 'yes']])
  })

  test('a clean first save to a new file writes once without asking', async () => {
    const h = harness([], clean)
    const out = await runSave({ target: 'new.psb', kind: 'save', history: openedHistory(null) }, h.ports)
    assert.equal(out.kind, 'saved')
    assert.deepEqual(h.log.writes.map((w) => w.handle), ['new.psb'])
  })

  test('a failed write still releases the asset and reports the error', async () => {
    const h = harness(['save'], lossy)
    const ports = { ...h.ports, write: async () => Promise.reject(new Error('disk full')) }
    await assert.rejects(runSave(original, ports), /disk full/)
    assert.equal(h.log.released.length, 1)
  })
})

describe('runSave for exports and copies', () => {
  test('an export to a new file with nothing lost writes once without asking and is a copy', async () => {
    const h = harness([], clean)
    const out = await runSave(exported('out.png'), h.ports)
    assert.equal(out.kind, 'copied')
    assert.equal(h.log.asks.length, 0)
    assert.deepEqual(h.log.writes.map((w) => w.handle), ['out.png'])
    assert.ok(out.kind === 'copied' && out.history.originalIntact)
  })

  test('an export with losses asks first: Cancel writes nothing, Save writes once', async () => {
    const cancelled = harness(['cancel'], lossy)
    assert.equal((await runSave(exported('out.png'), cancelled.ports)).kind, 'cancelled')
    assert.equal(cancelled.log.writes.length, 0)
    assert.deepEqual(cancelled.log.asks[0]?.precheck.degraded, lossy.degraded)
    assert.deepEqual(cancelled.log.asks[0]?.precheck.unverified, [])
    const saved = harness(['save'], lossy)
    assert.equal((await runSave(exported('out.png'), saved.ports)).kind, 'copied')
    assert.equal(saved.log.writes.length, 1)
    assert.equal(saved.log.encodes, 1)
  })

  test('an export onto the document\'s own file always asks, even with nothing lost', async () => {
    const cancelled = harness(['cancel'], clean)
    assert.equal((await runSave(exported('opened.psd'), cancelled.ports)).kind, 'cancelled')
    assert.equal(cancelled.log.writes.length, 0)
    assert.deepEqual(cancelled.log.asks.map((q) => [q.kind, q.replaces]), [['copy', 'yes']])
    assert.deepEqual(cancelled.log.asks[0]?.precheck.unverified, ['smart object linked'])
    const replaced = harness(['save'], clean)
    const out = await runSave(exported('opened.psd'), replaced.ports)
    assert.equal(out.kind, 'copied')
    assert.deepEqual(replaced.log.writes.map((w) => w.handle), ['opened.psd'])
    assert.ok(out.kind === 'copied' && !out.history.originalIntact)
    assert.deepEqual(out.kind === 'copied' ? out.history.accepted : null, [])
  })

  test('a target that only shares the own file\'s name asks and keeps the original counted as intact', async () => {
    const h = harness(['save'], clean)
    const out = await runSave(exported('same-name.psd'), h.ports)
    assert.deepEqual(h.log.asks.map((q) => q.replaces), ['maybe'])
    assert.equal(h.log.writes.length, 1)
    assert.ok(out.kind === 'copied' && out.history.originalIntact)
  })

  test('Choose Another Name writes the prechecked export once to the new file without asking again', async () => {
    const h = harness(['copy'], lossy, ['opened copy.psd'])
    const out = await runSave(exported('opened.psd'), h.ports)
    assert.equal(out.kind, 'copied')
    assert.equal(h.log.asks.length, 1)
    assert.deepEqual(h.log.writes.map((w) => w.handle), ['opened copy.psd'])
    assert.equal(h.log.encodes, 1)
  })

  test('an export never becomes a save, so the caller never clears the dirty marker for it', async () => {
    for (const target of ['opened.psd', 'same-name.psd', 'out.png']) {
      const h = harness(['save'], clean)
      const out = await runSave(exported(target), h.ports)
      assert.equal(out.kind, 'copied', target)
    }
  })
})

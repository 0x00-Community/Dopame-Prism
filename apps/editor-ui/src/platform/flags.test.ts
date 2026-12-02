import assert from 'node:assert/strict'
import { test } from 'node:test'
import { NO_GPU_DEBUG, parseFlags } from './flags.ts'

test('no parameters means no debug behaviour', () => {
  assert.deepEqual(parseFlags(''), { cpu: false, perf: false, budgetMiB: null, newDocument: null, gpu: NO_GPU_DEBUG })
})

test('every debug parameter is read once', () => {
  const f = parseFlags('?cpu&perf&budget=256&new=800x600&probe=10,20&prefix=0&prefixverify&pagedelay=50-400')
  assert.deepEqual(f, {
    cpu: true,
    perf: true,
    budgetMiB: 256,
    newDocument: { width: 800, height: 600 },
    gpu: { probe: { x: 10, y: 20 }, prefixCache: false, prefixVerify: true, pageDelay: [50, 400] },
  })
})

test('malformed values fall back the way the boot code always did', () => {
  const f = parseFlags('?budget=-3&new=abc&probe=1&prefix=1&pagedelay=x')
  assert.equal(f.budgetMiB, null)
  assert.deepEqual(f.newDocument, { width: 1920, height: 1080 })
  assert.equal(f.gpu.probe, null)
  assert.equal(f.gpu.prefixCache, true)
  assert.equal(f.gpu.pageDelay, null)
  assert.deepEqual(parseFlags('?pagedelay=120').gpu.pageDelay, [120, 120])
  assert.deepEqual(parseFlags('?pagedelay').gpu.pageDelay, [0, 0])
  assert.equal(parseFlags('?new=').newDocument, null)
  assert.deepEqual(parseFlags('?new=640').newDocument, { width: 640, height: 1080 })
})

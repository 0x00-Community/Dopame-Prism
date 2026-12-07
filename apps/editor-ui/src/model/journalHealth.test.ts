import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { cleanupText, damagedText, healthText, keptReason, keptTotal, openOnWorker, recoveredFromDamage } from './journalHealth.ts'
import type { JournalHealth } from './wire/snapshot.ts'

const ok: JournalHealth = { status: 'ok', kept_files: [], kept_bytes: 0, undiscarded: [], remove_failed: [], read_only: [], request_log: 'ok' }

describe('journal health', () => {
  test('a healthy journal says nothing', () => {
    assert.equal(healthText(ok, (id) => id), null)
  })

  test('kept files, read-only documents and damaged records are each named in plain words', () => {
    const text = healthText(
      { ...ok, status: 'degraded', kept_files: [{ name: 'D1.wal.1-2-0.tmp', bytes: 3 << 20 }], kept_bytes: 3 << 20, read_only: ['D2'], request_log: 'damaged' },
      (id) => (id === 'D2' ? 'photo.psd' : id),
    )
    assert.ok(text?.includes('“photo.psd” is read-only'))
    assert.ok(text?.includes('1 recovery file that no open or listed document uses was kept (3.0 MiB).'))
    assert.ok(text?.includes('record of finished edits was damaged'))
    const small = healthText({ ...ok, status: 'degraded', kept_files: [{ name: 'D1.pack.1-2-0.tmp', bytes: 4096 }], kept_bytes: 4096 }, (id) => id)
    assert.ok(small?.includes('was kept (4\u00a0KiB).'), small ?? '')
  })

  test('a damaged journal says where it stopped', () => {
    assert.equal(damagedText('cat.png', { last_good_revision: 7 }), '“cat.png” stopped at revision 7. Later edits may still exist; original recovery files were kept.')
    assert.ok(damagedText('D4', { last_good_revision: 0 }, 0).includes('cannot be opened'))
  })

  test('kept files carry a plain reason and a total', () => {
    const files = [
      { name: 'a.jlog', bytes: 10, reason: 'quarantined' as const },
      { name: 'D1.wal.cut-2', bytes: 5, reason: 'cut copy' as const },
      { name: 'x.tmp', bytes: 1 },
    ]
    assert.equal(keptTotal(files), 16)
    assert.equal(keptReason(files[0]!), 'after damage')
    assert.equal(keptReason(files[1]!), 'copy of a cut recovery file')
    assert.equal(keptReason(files[2]!), 'not used by any document')
  })

  test('a cleanup reply says what was removed and what stayed', () => {
    assert.equal(cleanupText({ removed: [{ name: 'a', bytes: 2048 }], removed_bytes: 2048, refused: [], failed: [] }), 'Removed 1 recovery file (2\u00a0KiB).')
    const partial = cleanupText({ removed: [], removed_bytes: 0, refused: ['b'], failed: ['c'] })
    assert.equal(partial, 'No recovery files were removed. 2 files were kept because they are in use or could not be removed.')
  })

  test('an unreadable layout is reported', () => {
    assert.ok(healthText({ ...ok, status: 'degraded', unreadable: ['abc'] }, (id) => id)?.includes('could not be read'))
  })

  test('an unreadable recovery folder says nothing can be recovered, created or opened until it can be read', () => {
    const text = healthText({ ...ok, status: 'degraded', directory: 'the recovery folder cannot be read: Permission denied' }, (id) => id)
    assert.ok(text?.startsWith('The recovery folder cannot be read'))
    assert.ok(text?.includes('restart the editor'))
  })

  test('a record of finished edits that could not be flushed is not reported as damage', () => {
    const text = healthText({ ...ok, status: 'degraded', request_log: 'unsynced' }, (id) => id)
    assert.equal(text, 'The record of finished edits could not be flushed to disk. Edits that need it wait until it can be.')
  })

  test('only an INTERRUPTED corrupt reply counts as recoverable damage', () => {
    const error = Object.assign(new Error('x'), { code: 'INTERRUPTED', details: { reason: 'corrupt' } })
    assert.equal(recoveredFromDamage(error), true)
    assert.equal(recoveredFromDamage(Object.assign(new Error('x'), { code: 'INTERRUPTED', details: null })), false)
    assert.equal(recoveredFromDamage(new Error('x')), false)
  })

  test('only the refusal for a document open on this worker counts as already recovered', () => {
    const refusal = (reason: string) => Object.assign(new Error(`INVALID_ARGUMENT: ${reason}`), { code: 'INVALID_ARGUMENT', reason })
    assert.equal(openOnWorker(refusal('journal D7 belongs to an open document'), 'D7'), true)
    assert.equal(openOnWorker(refusal('journal D7 belongs to an open document'), 'D1'), false)
    assert.equal(openOnWorker(refusal('journal D1 was recovered as D7, which is open'), 'D1'), false)
    assert.equal(openOnWorker(Object.assign(new Error('x'), { code: 'NOT_FOUND', reason: 'journal D7 belongs to an open document' }), 'D7'), false)
  })
})

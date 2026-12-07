import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { damagedText, healthText, recoveredFromDamage } from './journalHealth.ts'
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
    assert.equal(damagedText('cat.png', { last_good_revision: 7 }), '“cat.png” stopped at step 7. Later edits may still exist; original recovery files were kept.')
    assert.ok(damagedText('D4', { last_good_revision: 0 }, 0).includes('cannot be opened'))
  })

  test('only an INTERRUPTED corrupt reply counts as recoverable damage', () => {
    const error = Object.assign(new Error('x'), { code: 'INTERRUPTED', details: { reason: 'corrupt' } })
    assert.equal(recoveredFromDamage(error), true)
    assert.equal(recoveredFromDamage(Object.assign(new Error('x'), { code: 'INTERRUPTED', details: null })), false)
    assert.equal(recoveredFromDamage(new Error('x')), false)
  })
})

import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { importLegacyStorage, LEGACY_MARK, legacyImportPending } from './legacyStorage.ts'

function memory(init: Record<string, string> = {}) {
  const map = new Map(Object.entries(init))
  return { map, getItem: (k: string) => map.get(k) ?? null, setItem: (k: string, v: string) => void map.set(k, v) }
}

const serve = (body: unknown, ok = true) => (async () => ({ ok, json: async () => body }) as Response) as unknown as typeof fetch

describe('importLegacyStorage', () => {
  test('copies the old items this app lacks, keeps its own, and sets the mark', async () => {
    const storage = memory({ 'editor.prefs': 'new' })
    assert.equal(legacyImportPending(storage), true)
    const copied = await importLegacyStorage(storage, serve({ items: { 'editor.prefs': 'old', 'dopame-ps.actions.v1': '[]', bad: 3 } }))
    assert.equal(copied, 1)
    assert.equal(storage.map.get('editor.prefs'), 'new')
    assert.equal(storage.map.get('dopame-ps.actions.v1'), '[]')
    assert.equal(legacyImportPending(storage), false)
  })

  test('a failed request copies nothing and tries again next start', async () => {
    const storage = memory()
    assert.equal(await importLegacyStorage(storage, serve({}, false)), 0)
    assert.equal(storage.map.has(LEGACY_MARK), false)
    assert.equal(await importLegacyStorage(storage, (async () => { throw new Error('down') }) as unknown as typeof fetch), 0)
    assert.equal(await importLegacyStorage(storage, serve({ items: {} })), 0)
    assert.equal(storage.map.has(LEGACY_MARK), true)
  })
})

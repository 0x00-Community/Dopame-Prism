import assert from 'node:assert/strict'
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { afterEach, describe, test } from 'node:test'
import { legacyStorage, moveLegacyData } from './legacy.ts'

let roots: string[] = []
afterEach(() => {
  for (const root of roots) rmSync(root, { recursive: true, force: true })
  roots = []
})

function place(): { apps: string; storage: string; old: string; fresh: string } {
  const root = mkdtempSync(join(tmpdir(), 'legacy-test-'))
  roots.push(root)
  const apps = join(root, 'acde', 'apps')
  const storage = join(root, 'acde', 'storage')
  const old = join(apps, 'dopame-ps')
  const fresh = join(apps, 'dopame-prism')
  mkdirSync(join(old, 'journal'), { recursive: true })
  mkdirSync(join(old, 'assets'), { recursive: true })
  writeFileSync(join(old, 'journal', 'D1.wal'), 'wal')
  mkdirSync(fresh, { recursive: true })
  mkdirSync(storage, { recursive: true })
  return { apps, storage, old, fresh }
}

describe('moveLegacyData', () => {
  test('moves the old data dir into the empty new one and leaves a note', () => {
    const { old, fresh } = place()
    assert.match(moveLegacyData(fresh, 'dopame-prism', () => false) ?? '', /^moved journal, assets|^moved assets, journal/)
    assert.equal(readFileSync(join(fresh, 'journal', 'D1.wal'), 'utf8'), 'wal')
    assert.deepEqual(readdirSync(old), ['MOVED.txt'])
    assert.equal(moveLegacyData(fresh, 'dopame-prism', () => false), null, 'a second start finds nothing to move')
  })

  test('leaves the old dir alone when the new one has data, a worker uses it, or the app id is a dev copy', () => {
    const { old, fresh, apps } = place()
    assert.match(moveLegacyData(fresh, 'dopame-prism', () => true) ?? '', /still using it/)
    writeFileSync(join(fresh, 'keep'), '')
    assert.match(moveLegacyData(fresh, 'dopame-prism', () => false) ?? '', /already has data/)
    const copy = join(apps, 'dopame-prism-m390')
    assert.equal(moveLegacyData(copy, 'dopame-prism-m390', () => false), null)
    assert.ok(existsSync(join(old, 'journal', 'D1.wal')))
  })
})

describe('legacyStorage', () => {
  const utf16 = (s: string) => new Uint8Array(Buffer.from(s, 'utf16le'))

  test('reads the old localStorage database without touching it', async () => {
    const { storage, fresh } = place()
    const dir = join(storage, 'app-dopame-ps')
    mkdirSync(dir)
    const { Database } = (await import('bun:sqlite' as string)) as { Database: new (path: string) => { run(sql: string, ...args: unknown[]): void; close(): void } }
    const db = new Database(join(dir, 'localstorage.sqlite3'))
    db.run('CREATE TABLE items (key BLOB NOT NULL UNIQUE, value BLOB NOT NULL)')
    db.run('INSERT INTO items VALUES (?1, ?2)', utf16('dopame-ps.actions.v1'), utf16('[{"name":"Café"}]'))
    db.close()
    const before = readFileSync(join(dir, 'localstorage.sqlite3'))
    assert.deepEqual(await legacyStorage(fresh, 'dopame-prism'), { 'dopame-ps.actions.v1': '[{"name":"Café"}]' })
    assert.deepEqual(readFileSync(join(dir, 'localstorage.sqlite3')), before)
    assert.deepEqual(await legacyStorage(fresh, 'dopame-prism-m390'), {})
  })

  test('falls back to the older JSON file and to nothing', async () => {
    const { storage, fresh } = place()
    assert.deepEqual(await legacyStorage(fresh, 'dopame-prism'), {})
    writeFileSync(join(storage, 'app-dopame-ps.json'), JSON.stringify({ a: 'b', n: 1 }))
    assert.deepEqual(await legacyStorage(fresh, 'dopame-prism'), { a: 'b' })
  })
})

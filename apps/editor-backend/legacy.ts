import { spawnSync } from 'node:child_process'
import { copyFileSync, existsSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, statSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, dirname, join } from 'node:path'

export const APP_ID = 'dopame-prism'
export const LEGACY_ID = 'dopame-ps'

const isDir = (path: string): boolean => statSync(path, { throwIfNoEntry: false })?.isDirectory() ?? false

export function workerUsing(dir: string): boolean {
  const ps = spawnSync('ps', ['-Ao', 'args='], { encoding: 'utf8' })
  if (ps.error || ps.status !== 0) return false
  return ps.stdout.split('\n').some((line) => line.endsWith(` --data-dir ${dir}`) || line.includes(` --data-dir ${dir} `))
}

export function moveLegacyData(dataDir: string, appId: string | undefined, busy: (dir: string) => boolean = workerUsing): string | null {
  if (appId !== APP_ID || basename(dataDir) !== APP_ID) return null
  const old = join(dirname(dataDir), LEGACY_ID)
  if (!isDir(old)) return null
  const entries = readdirSync(old).filter((name) => name !== 'MOVED.txt')
  if (entries.length === 0) return null
  if (isDir(dataDir) && readdirSync(dataDir).length > 0) return `left ${old} alone: ${dataDir} already has data`
  if (busy(old)) return `left ${old} alone: a worker of the old app id is still using it`
  const moved: string[] = []
  try {
    for (const name of entries) {
      renameSync(join(old, name), join(dataDir, name))
      moved.push(name)
    }
  } catch (error) {
    return `moved ${moved.length} of ${entries.length} entries from ${old}, then failed: ${(error as Error).message}`
  }
  writeFileSync(join(old, 'MOVED.txt'), `Dopame PS was renamed Dopame Prism (app id ${APP_ID}). On ${new Date().toISOString()} its data (${moved.join(', ')}) moved to ${dataDir}.\n`)
  return `moved ${moved.join(', ')} from ${old}`
}

interface SqliteDatabase {
  query(sql: string): { all(): { key: Uint8Array; value: Uint8Array }[] }
  close(): void
}

const utf16 = new TextDecoder('utf-16le')

export async function legacyStorage(dataDir: string, appId: string | undefined): Promise<Record<string, string>> {
  if (appId !== APP_ID || basename(dataDir) !== APP_ID) return {}
  const storage = join(dirname(dirname(dataDir)), 'storage')
  const dir = join(storage, `app-${LEGACY_ID}`)
  const db = join(dir, 'localstorage.sqlite3')
  if (existsSync(db)) {
    const tmp = mkdtempSync(join(tmpdir(), 'dopame-prism-legacy-'))
    try {
      for (const suffix of ['', '-wal']) if (existsSync(db + suffix)) copyFileSync(db + suffix, join(tmp, `localstorage.sqlite3${suffix}`))
      const { Database } = (await import('bun:sqlite' as string)) as { Database: new (path: string) => SqliteDatabase }
      const conn = new Database(join(tmp, 'localstorage.sqlite3'))
      try {
        return Object.fromEntries(conn.query('SELECT key, value FROM items').all().map((row) => [utf16.decode(row.key), utf16.decode(row.value)]))
      } finally {
        conn.close()
      }
    } finally {
      rmSync(tmp, { recursive: true, force: true })
    }
  }
  const json = join(storage, `app-${LEGACY_ID}.json`)
  if (!existsSync(json)) return {}
  const parsed: unknown = JSON.parse(readFileSync(json, 'utf8'))
  if (!parsed || typeof parsed !== 'object') return {}
  return Object.fromEntries(Object.entries(parsed).filter((entry): entry is [string, string] => typeof entry[1] === 'string'))
}

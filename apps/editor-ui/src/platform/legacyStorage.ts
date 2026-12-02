export const LEGACY_MARK = 'dopame-prism.legacy-storage'

type Storage = Pick<globalThis.Storage, 'getItem' | 'setItem'>

export function legacyImportPending(storage: Storage | undefined = globalThis.localStorage): boolean {
  try {
    return !!storage && storage.getItem(LEGACY_MARK) === null
  } catch {
    return false
  }
}

export async function importLegacyStorage(storage: Storage = globalThis.localStorage, get: typeof fetch = fetch, timeoutMs = 3000): Promise<number> {
  const abort = new AbortController()
  const timer = setTimeout(() => abort.abort(), timeoutMs)
  let items: Record<string, unknown>
  try {
    const response = await get('/legacy-storage', { signal: abort.signal })
    if (!response.ok) return 0
    const body = (await response.json()) as { items?: Record<string, unknown> }
    items = body.items ?? {}
  } catch {
    return 0
  } finally {
    clearTimeout(timer)
  }
  let copied = 0
  try {
    for (const [key, value] of Object.entries(items)) {
      if (typeof value !== 'string' || key === LEGACY_MARK || storage.getItem(key) !== null) continue
      storage.setItem(key, value)
      copied++
    }
    storage.setItem(LEGACY_MARK, new Date().toISOString())
  } catch {
  }
  return copied
}

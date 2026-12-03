export const LEGACY_MARK = 'dopame-prism.legacy-storage'
export const LEGACY_RELOADED = 'legacy-storage-reloaded'

type Storage = Pick<globalThis.Storage, 'getItem' | 'setItem'>

function reloaded(href: string): boolean {
  try {
    return new URL(href).searchParams.has(LEGACY_RELOADED)
  } catch {
    return false
  }
}

export function legacyImportPending(storage: Storage | undefined = globalThis.localStorage, href: string = globalThis.location?.href ?? ''): boolean {
  try {
    return !!storage && storage.getItem(LEGACY_MARK) === null && !reloaded(href)
  } catch {
    return false
  }
}

export function legacyReloadUrl(href: string): string {
  const url = new URL(href)
  url.searchParams.set(LEGACY_RELOADED, '1')
  return url.href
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
    return storage.getItem(LEGACY_MARK) === null ? 0 : copied
  } catch {
    return 0
  }
}

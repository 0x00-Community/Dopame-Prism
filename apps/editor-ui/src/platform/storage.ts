export interface Persisted<T, S = T> {
  load(): T
  save(value: S): boolean
}

export function persisted<T, S = T>(
  key: string | readonly string[],
  parse: (stored: unknown) => T,
  fallback: () => T,
  encode?: (value: S) => unknown,
): Persisted<T, S> {
  const keys: readonly string[] = typeof key === 'string' ? [key] : key
  return {
    load() {
      try {
        let raw: string | null | undefined = null
        for (const k of keys) {
          raw = globalThis.localStorage?.getItem(k)
          if (raw !== null && raw !== undefined) break
        }
        return raw === null || raw === undefined ? fallback() : parse(JSON.parse(raw))
      } catch {
        return fallback()
      }
    },
    save(value) {
      try {
        globalThis.localStorage?.setItem(keys[0]!, JSON.stringify(encode ? encode(value) : value))
        return true
      } catch {
        return false
      }
    },
  }
}

export const DEFAULT_EXTRAS: readonly string[] = ['historyBrush', 'blur', 'dodge']

const EXTRAS_KEY = 'dopame.toolbar.extras'

export function loadExtras(): readonly string[] {
  try {
    const v: unknown = JSON.parse(globalThis.localStorage?.getItem(EXTRAS_KEY) ?? 'null')
    return Array.isArray(v) ? v.filter((x): x is string => typeof x === 'string') : DEFAULT_EXTRAS
  } catch {
    return DEFAULT_EXTRAS
  }
}

export function saveExtras(extras: readonly string[]): void {
  try {
    globalThis.localStorage?.setItem(EXTRAS_KEY, JSON.stringify(extras))
  } catch {}
}

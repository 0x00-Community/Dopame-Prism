import type { AppState } from './store.ts'

export const FLOATING_KEYS = [
  'history', 'navigator', 'histogram', 'info', 'brush', 'type', 'comps', 'notes',
  'measure', 'toolPresets', 'cloneSource', 'gradients', 'patterns', 'shapes', 'glyphs', 'textStyles',
] as const

export type FloatingKey = (typeof FLOATING_KEYS)[number]

export function floatingPanels(s: AppState, key: FloatingKey, open: boolean): AppState['panels'] {
  const next = { ...s.panels }
  for (const k of FLOATING_KEYS) next[k] = false
  next[key] = open
  return next
}

export function isFloating(key: string): key is FloatingKey {
  return (FLOATING_KEYS as readonly string[]).includes(key)
}

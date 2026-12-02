export interface NavEntry {
  readonly label: string
  readonly disabled?: boolean
  readonly separator?: boolean
  readonly submenu?: boolean
}

export interface KeyInput {
  readonly key: string
  readonly metaKey?: boolean
  readonly ctrlKey?: boolean
  readonly altKey?: boolean
  readonly shiftKey?: boolean
}

export type MenuAction =
  | { readonly kind: 'move'; readonly to: number }
  | { readonly kind: 'activate'; readonly at: number }
  | { readonly kind: 'openSub'; readonly at: number }
  | { readonly kind: 'closeSub' }
  | { readonly kind: 'sibling'; readonly dir: -1 | 1 }
  | { readonly kind: 'close' }
  | { readonly kind: 'tab' }
  | { readonly kind: 'none' }

export const TYPE_AHEAD_MS = 800

const usable = (e: NavEntry | undefined, skipDisabled: boolean): boolean => !!e && !e.separator && !(skipDisabled && e.disabled)

export function step(items: readonly NavEntry[], at: number | null, dir: -1 | 1, wrap: boolean, skipDisabled = false): number | null {
  const n = items.length
  if (n === 0) return null
  if (at === null) return edge(items, dir === 1 ? 'first' : 'last', skipDisabled)
  for (let i = 1; i <= n; i++) {
    let j = at + dir * i
    if (j < 0 || j >= n) {
      if (!wrap) return at
      j = (j + n) % n
    }
    if (usable(items[j], skipDisabled)) return j
  }
  return at
}

export function edge(items: readonly NavEntry[], which: 'first' | 'last', skipDisabled = false): number | null {
  const n = items.length
  for (let i = 0; i < n; i++) {
    const j = which === 'first' ? i : n - 1 - i
    if (usable(items[j], skipDisabled)) return j
  }
  return null
}

export function printable(e: KeyInput): boolean {
  return e.key.length === 1 && e.key !== ' ' && !e.metaKey && !e.ctrlKey && !e.altKey
}

export class TypeAhead {
  private text = ''
  private last = -Infinity

  constructor(private readonly timeout = TYPE_AHEAD_MS) {}

  feed(ch: string, now: number): string {
    if (now - this.last > this.timeout) this.text = ''
    this.last = now
    this.text += ch.toLowerCase()
    return this.text
  }

  get active(): boolean {
    return this.text.length > 0
  }

  reset(): void {
    this.text = ''
    this.last = -Infinity
  }
}

export function findLabel(items: readonly NavEntry[], at: number | null, typed: string, skipDisabled = false): number | null {
  const n = items.length
  if (n === 0 || !typed) return null
  const repeat = [...typed].every((c) => c === typed[0])
  const needle = repeat ? typed[0]! : typed
  const start = at === null ? 0 : repeat || typed.length === 1 ? at + 1 : at
  for (let i = 0; i < n; i++) {
    const j = (start + i) % n
    const e = items[j]
    if (usable(e, skipDisabled) && e!.label.trim().toLowerCase().startsWith(needle)) return j
  }
  return null
}

export function menuKey(e: KeyInput, items: readonly NavEntry[], at: number | null, sub: boolean, typed: () => string): MenuAction {
  if (e.metaKey || e.ctrlKey) return { kind: 'none' }
  const k = e.key
  if (k === 'ArrowDown' || k === 'ArrowUp') {
    const to = step(items, at, k === 'ArrowDown' ? 1 : -1, true)
    return to === null ? { kind: 'none' } : { kind: 'move', to }
  }
  if (k === 'Home' || k === 'End' || k === 'PageUp' || k === 'PageDown') {
    const to = edge(items, k === 'Home' || k === 'PageUp' ? 'first' : 'last')
    return to === null ? { kind: 'none' } : { kind: 'move', to }
  }
  const current = at === null ? undefined : items[at]
  if (k === 'ArrowRight') return current?.submenu && !current.disabled ? { kind: 'openSub', at: at! } : { kind: 'sibling', dir: 1 }
  if (k === 'ArrowLeft') return sub ? { kind: 'closeSub' } : { kind: 'sibling', dir: -1 }
  if (k === 'Escape') return sub ? { kind: 'closeSub' } : { kind: 'close' }
  if (k === 'Tab') return { kind: 'tab' }
  if (k === 'Enter' || k === ' ') {
    if (at === null || !current) return { kind: 'none' }
    if (current.submenu) return current.disabled ? { kind: 'none' } : { kind: 'openSub', at }
    return { kind: 'activate', at }
  }
  if (printable(e)) {
    const to = findLabel(items, at, typed())
    return to === null ? { kind: 'none' } : { kind: 'move', to }
  }
  return { kind: 'none' }
}

export type ListAction =
  | { readonly kind: 'open'; readonly to: number | null }
  | { readonly kind: 'move'; readonly to: number }
  | { readonly kind: 'choose'; readonly at: number }
  | { readonly kind: 'close' }
  | { readonly kind: 'none' }

export function listKey(e: KeyInput, items: readonly NavEntry[], open: boolean, at: number | null, typed: () => string): ListAction {
  if (e.metaKey || e.ctrlKey) return { kind: 'none' }
  const k = e.key
  if (!open) {
    if (k === 'Enter' || k === ' ' || k === 'ArrowDown' || k === 'ArrowUp' || (e.altKey && k === 'ArrowDown')) return { kind: 'open', to: at ?? edge(items, 'first', true) }
    return { kind: 'none' }
  }
  if (e.altKey && k === 'ArrowUp') return at === null ? { kind: 'close' } : { kind: 'choose', at }
  if (e.altKey) return { kind: 'none' }
  if (k === 'ArrowDown' || k === 'ArrowUp') {
    const to = step(items, at, k === 'ArrowDown' ? 1 : -1, false, true)
    return to === null ? { kind: 'none' } : { kind: 'move', to }
  }
  if (k === 'Home' || k === 'End' || k === 'PageUp' || k === 'PageDown') {
    const to = edge(items, k === 'Home' || k === 'PageUp' ? 'first' : 'last', true)
    return to === null ? { kind: 'none' } : { kind: 'move', to }
  }
  if (k === 'Enter' || k === ' ') return at === null ? { kind: 'close' } : { kind: 'choose', at }
  if (k === 'Escape' || k === 'Tab') return { kind: 'close' }
  if (printable(e)) {
    const to = findLabel(items, at, typed(), true)
    return to === null ? { kind: 'none' } : { kind: 'move', to }
  }
  return { kind: 'none' }
}

export type BarAction =
  | { readonly kind: 'focus'; readonly to: number }
  | { readonly kind: 'open'; readonly at: number; readonly item: 'first' | 'last' }
  | { readonly kind: 'close' }
  | { readonly kind: 'leave' }
  | { readonly kind: 'none' }

export function barKey(e: KeyInput, count: number, at: number, open: boolean): BarAction {
  if (e.metaKey || e.ctrlKey || e.altKey || count === 0) return { kind: 'none' }
  const k = e.key
  if (k === 'ArrowRight' || k === 'ArrowLeft') return { kind: 'focus', to: (at + (k === 'ArrowRight' ? 1 : -1) + count) % count }
  if (k === 'Home') return { kind: 'focus', to: 0 }
  if (k === 'End') return { kind: 'focus', to: count - 1 }
  if (k === 'ArrowDown' || k === 'Enter' || k === ' ') return { kind: 'open', at, item: 'first' }
  if (k === 'ArrowUp') return { kind: 'open', at, item: 'last' }
  if (k === 'Escape') return open ? { kind: 'close' } : { kind: 'leave' }
  if (k === 'Tab') return { kind: 'leave' }
  return { kind: 'none' }
}

export function isMenuBarKey(e: KeyInput & { readonly code: string }): boolean {
  if (e.metaKey || e.altKey || e.shiftKey) return false
  return (e.code === 'F10' && !e.ctrlKey) || (e.code === 'F2' && !!e.ctrlKey)
}

export const RELEASE_SLOP = 4

export function releaseChooses(pressedInside: boolean, opened: { readonly x: number; readonly y: number }, at: { readonly x: number; readonly y: number }): boolean {
  return pressedInside || Math.hypot(at.x - opened.x, at.y - opened.y) > RELEASE_SLOP
}

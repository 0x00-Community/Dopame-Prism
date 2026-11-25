const PLACES = 'dopame.dialogPlaces'

interface Session {
  readonly id: string
  readonly remember: boolean
  readonly stored: readonly unknown[]
  readonly slots: unknown[]
  readonly opened: unknown[]
  readonly setters: Array<(v: unknown) => void>
}

const memory = new Map<string, readonly unknown[]>()
const seeds = new Map<string, readonly unknown[]>()
const sessions = new Map<string, Session>()

function storage(): Storage | null {
  try {
    return globalThis.localStorage ?? null
  } catch {
    return null
  }
}

function remembered(id: string): readonly unknown[] {
  return memory.get(id) ?? []
}

function plain(v: unknown): v is Record<string, unknown> {
  if (typeof v !== 'object' || v === null) return false
  const proto = Object.getPrototypeOf(v) as unknown
  return proto === Object.prototype || proto === null
}

export function conform(stored: unknown, fallback: unknown): unknown {
  if (stored === undefined) return fallback
  if (fallback === null || fallback === undefined) return stored === null ? fallback : stored
  if (stored === null || typeof stored !== typeof fallback) return fallback
  if (typeof fallback === 'number') return Number.isFinite(stored) ? stored : fallback
  if (Array.isArray(fallback)) {
    if (!Array.isArray(stored)) return fallback
    if (fallback.length === 0) return stored
    return stored.map((v, i) => conform(v, i < fallback.length ? fallback[i] : fallback[fallback.length - 1]))
  }
  if (plain(fallback)) {
    if (!plain(stored)) return fallback
    if ('kind' in fallback && 'kind' in stored && fallback.kind !== stored.kind) return fallback
    const out: Record<string, unknown> = {}
    for (const [k, v] of Object.entries(fallback)) out[k] = k in stored ? conform(stored[k], v) : v
    return out
  }
  if (typeof fallback === 'object') return fallback
  return stored
}

export function openSession(id: string, remember: boolean): Session {
  const seed = seeds.get(id)
  seeds.delete(id)
  const session: Session = { id, remember, stored: seed ?? (remember ? remembered(id) : []), slots: [], opened: [], setters: [] }
  sessions.set(id, session)
  return session
}

export function closeSession(session: Session): void {
  if (sessions.get(session.id) === session) sessions.delete(session.id)
}

export function initialSlot<T>(session: Session, k: number, fallback: T): T {
  const value = k < session.stored.length ? (conform(session.stored[k], fallback) as T) : fallback
  session.opened[k] = value
  return value
}

export function stickySlots(dialog: string): unknown[] {
  const live = sessions.get(dialog)
  return [...(live ? live.slots : remembered(dialog))]
}

export function loadSticky(dialog: string, slots: readonly unknown[]): void {
  seeds.set(dialog, [...slots])
}

export function hasDialogValues(id: string): boolean {
  return (sessions.get(id)?.setters.length ?? 0) > 0
}

export function resetDialog(id: string): void {
  const session = sessions.get(id)
  if (!session) return
  session.setters.forEach((set, k) => set(session.opened[k]))
}

export function commitDialog(id: string): void {
  const session = sessions.get(id)
  if (!session?.remember) return
  memory.set(id, [...session.slots])
}

export interface Place {
  readonly x: number
  readonly y: number
}

function places(): Record<string, Place> {
  try {
    const v: unknown = JSON.parse(storage()?.getItem(PLACES) ?? '{}')
    return plain(v) ? (v as Record<string, Place>) : {}
  } catch {
    return {}
  }
}

export function loadPlace(id: string): Place | null {
  const p = places()[id]
  return p && Number.isFinite(p.x) && Number.isFinite(p.y) ? { x: p.x, y: p.y } : null
}

export function savePlace(id: string, place: Place): void {
  try {
    storage()?.setItem(PLACES, JSON.stringify({ ...places(), [id]: { x: Math.round(place.x), y: Math.round(place.y) } }))
  } catch {
    return
  }
}

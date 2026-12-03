import type { DocumentSession } from '../../session/session.ts'

const attached = new WeakMap<DocumentSession, Map<object, unknown>>()

export function docState<T>(init: () => T): (doc: DocumentSession) => T {
  const key = {}
  return (doc) => {
    let slots = attached.get(doc)
    if (!slots) {
      slots = new Map()
      attached.set(doc, slots)
    }
    if (!slots.has(key)) slots.set(key, init())
    return slots.get(key) as T
  }
}

export function carryDocState(from: DocumentSession, to: DocumentSession): void {
  const slots = attached.get(from)
  if (slots) attached.set(to, slots)
}

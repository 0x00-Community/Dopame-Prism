import type { DisplayFactory } from '../display.ts'
import { DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import { guarded } from './internal.ts'
import { adopt } from './view.ts'

let untitled = 0

let factory: DisplayFactory | null = null

export function setDisplayFactory(next: DisplayFactory): void {
  factory = next
}

export function displayFactory(): DisplayFactory {
  if (!factory) throw new Error('The display is not ready yet.')
  return factory
}

export function newDocument(name: string, width: number, height: number, background: 'white' | 'transparent', profile = 'srgb'): Promise<void> {
  return guarded(async () => {
    store.set({ status: `Creating ${width} × ${height}…`, dialog: null })
    adopt(await DocumentSession.create(displayFactory(), name || `Untitled-${++untitled}`, width, height, background, profile))
  }) as Promise<void>
}

export function duplicateDocument(): Promise<void> {
  const doc = store.doc
  if (!doc) return Promise.resolve()
  return guarded(async () => {
    adopt(await DocumentSession.duplicate(displayFactory(), doc, `${doc.snapshot.name} copy`))
  }) as Promise<void>
}

export function nextUntitled(): string {
  return `Untitled-${untitled + 1}`
}

export function closeAll(): void {
  for (const doc of [...store.state.docs]) closeDocument(doc.id)
}

export function closeDocument(id = store.state.activeDoc): void {
  const doc = store.state.docs.find((d) => d.id === id)
  if (!doc) return
  doc.close()
  store.set((s) => {
    const docs = s.docs.filter((d) => d.id !== id)
    const guides = Object.fromEntries(Object.entries(s.guides).filter(([key]) => key !== id))
    const active = s.activeDoc === id
    const owned = active ? { transform: null, crop: null, textEdit: null, draft: null, activePath: null, penSubpath: null, pathAnchor: null } : {}
    return { docs, guides, ...owned, activeDoc: active ? (docs[docs.length - 1]?.id ?? null) : s.activeDoc }
  })
}

import { CpuDisplay } from '../../cpu/display.ts'
import { DocGpu } from '../../gpu/engine.ts'
import type { DisplayFactory } from '../display.ts'
import { DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import { guarded } from './internal.ts'
import { adopt } from './view.ts'

let untitled = 0

export function displayFactory(): DisplayFactory {
  const engine = store.state.engine
  if (engine && !store.state.cpu) return (width, height) => new DocGpu(engine, width, height)
  return (width, height, composite) => new CpuDisplay(width, height, composite)
}

export function newDocument(name: string, width: number, height: number, background: 'white' | 'transparent'): Promise<void> {
  return guarded(async () => {
    store.set({ status: `Creating ${width} × ${height}…`, dialog: null })
    adopt(await DocumentSession.create(displayFactory(), name || `Untitled-${++untitled}`, width, height, background))
  }) as Promise<void>
}

// Image > Duplicate: a copy of the document with all its layers, as a new tab.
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

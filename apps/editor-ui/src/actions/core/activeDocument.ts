import { store, type AppState } from '../../state/store.ts'
import { keepDocUi, ownedStatus, switchDocUi } from '../../state/docUi.ts'

interface SwitchHooks {
  readonly end: (all: boolean) => void
  readonly editing: (s: AppState) => boolean
}

let hooks: SwitchHooks = { end: () => undefined, editing: () => false }

export function onDocumentSwitch(next: SwitchHooks): void {
  hooks = next
}

export type ModalHandling = 'park' | 'close' | 'end' | 'keep'

interface SwitchOptions {
  readonly modals?: ModalHandling
}

export function setActiveDocument(id: string | null, patch: (s: AppState) => Partial<AppState> = () => ({}), options: SwitchOptions = {}): void {
  const modals = options.modals ?? 'park'
  const switching = store.state.activeDoc !== id && modals !== 'keep'
  if (switching) hooks.end(modals !== 'park')
  const parked = switching && modals === 'park' && hooks.editing(store.state) ? ownedStatus(store.state) : null
  store.set((s) => {
    const changes = patch(s)
    const next = { ...s, ...changes }
    const open = next.docs.map((d) => d.id)
    return { ...changes, ...(switching ? switchDocUi(next, id, open, parked) : keepDocUi(next, open)), activeDoc: id }
  })
  if (switching && modals === 'end') hooks.end(true)
}

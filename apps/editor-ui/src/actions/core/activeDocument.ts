import { store, type AppState } from '../../state/store.ts'
import { keepDocUi, switchDocUi } from '../../state/docUi.ts'

let endModals: (all: boolean) => void = () => undefined

export function onDocumentSwitch(end: (all: boolean) => void): void {
  endModals = end
}

export type ModalHandling = 'park' | 'close' | 'end' | 'keep'

interface SwitchOptions {
  readonly modals?: ModalHandling
}

export function setActiveDocument(id: string | null, patch: (s: AppState) => Partial<AppState> = () => ({}), options: SwitchOptions = {}): void {
  const modals = options.modals ?? 'park'
  const switching = store.state.activeDoc !== id && modals !== 'keep'
  if (switching) endModals(modals !== 'park')
  store.set((s) => {
    const changes = patch(s)
    const next = { ...s, ...changes }
    const open = next.docs.map((d) => d.id)
    return { ...changes, ...(switching ? switchDocUi(next, id, open) : keepDocUi(next, open)), activeDoc: id }
  })
  if (switching && modals === 'end') endModals(true)
}

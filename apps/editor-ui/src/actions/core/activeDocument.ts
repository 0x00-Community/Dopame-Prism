import { store, type AppState } from '../../state/store.ts'
import { keepDocUi, switchDocUi } from '../../state/docUi.ts'

let endModals: () => void = () => undefined

export function onDocumentSwitch(end: () => void): void {
  endModals = end
}

interface SwitchOptions {
  readonly keepModals?: boolean
}

export function setActiveDocument(id: string | null, patch: (s: AppState) => Partial<AppState> = () => ({}), options: SwitchOptions = {}): void {
  const switching = store.state.activeDoc !== id && !options.keepModals
  if (switching) endModals()
  store.set((s) => {
    const changes = patch(s)
    const next = { ...s, ...changes }
    const open = next.docs.map((d) => d.id)
    return { ...changes, ...(switching ? switchDocUi(next, id, open) : keepDocUi(next, open)), activeDoc: id }
  })
}

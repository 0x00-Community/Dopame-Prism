import { store, type AppState } from '../../state/store.ts'

let endModals: () => void = () => undefined

export function onDocumentSwitch(end: () => void): void {
  endModals = end
}

interface SwitchOptions {
  readonly keepModals?: boolean
}

export function setActiveDocument(id: string | null, patch: (s: AppState) => Partial<AppState> = () => ({}), options: SwitchOptions = {}): void {
  if (store.state.activeDoc !== id && !options.keepModals) endModals()
  store.set((s) => ({ ...patch(s), activeDoc: id }))
}

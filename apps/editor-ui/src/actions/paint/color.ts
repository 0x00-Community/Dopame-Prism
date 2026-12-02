import { store } from '../../state/store.ts'

export function swapColors(): void {
  store.set((s) => ({ fg: s.bg, bg: s.fg }))
}

export function resetColors(): void {
  if (store.doc?.maskTarget) store.set({ fg: [255, 255, 255], bg: [0, 0, 0] })
  else store.set({ fg: [0, 0, 0], bg: [255, 255, 255] })
}

import { store } from '../store.ts'

export function swapColors(): void {
  store.set((s) => ({ fg: s.bg, bg: s.fg }))
}

export function resetColors(): void {
  store.set({ fg: [0, 0, 0], bg: [255, 255, 255] })
}

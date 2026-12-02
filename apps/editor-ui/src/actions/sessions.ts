import { store } from '../state/store.ts'
import { cancelCrop } from './image.ts'
import { firstModal, SESSION_ORDER } from './modal.ts'

export function endSession(): boolean {
  const modal = firstModal(SESSION_ORDER)
  if (modal) modal.cancel()
  return !!modal
}

export function historyBlocked(): boolean {
  if (store.state.dialog) return true
  return endSession()
}

export function afterHistory(): void {
  if (store.state.crop) cancelCrop()
  if (store.state.perspCrop) store.set({ perspCrop: null })
  store.set({ canvasMenu: null, ...(store.state.curvature ? { curvature: null, penSubpath: null } : {}) })
}

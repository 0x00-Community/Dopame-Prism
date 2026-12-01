import { store } from '../state/store.ts'
import { cancelCrop } from './image.ts'
import { cancelFieldBlur } from './fieldBlur.ts'
import { cancelIrisBlur } from './irisBlur.ts'
import { penFinish } from './paths.ts'
import { cancelPuppetWarp } from './puppet.ts'
import { cancelPerspectiveWarp } from './perspectiveWarp.ts'
import { cancelContentAwareFill } from './contentAwareFill.ts'
import { cancelRemove } from './remove.ts'
import { cancelDraft } from './selection.ts'
import { cancelText } from './text.ts'
import { cancelTiltShift } from './tiltShift.ts'
import { cancelTransform } from './transform.ts'
import { cancelWarp } from './warp.ts'

function openSession(): (() => void) | null {
  const s = store.state
  if (s.transform) return cancelTransform
  if (s.warp) return cancelWarp
  if (s.puppet) return cancelPuppetWarp
  if (s.perspWarp) return cancelPerspectiveWarp
  if (s.caFill) return cancelContentAwareFill
  if (s.removeDraft && !s.removeDraft.live) return cancelRemove
  if (s.iris) return cancelIrisBlur
  if (s.tiltShift) return cancelTiltShift
  if (s.fieldBlur) return cancelFieldBlur
  if (s.textEdit) return cancelText
  if (s.draft) return cancelDraft
  if (s.penSubpath !== null) return penFinish
  return null
}

export function endSession(): boolean {
  const cancel = openSession()
  if (cancel) cancel()
  return !!cancel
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

import { store, type AppState, type ToolId } from '../state/store.ts'
import { cancelContentAwareFill, commitContentAwareFill } from './contentAwareFill.ts'
import { cancelFieldBlur, commitFieldBlur } from './fieldBlur.ts'
import { cancelCrop, commitCrop, commitPerspectiveCrop, setPerspectiveCrop } from './image.ts'
import { cancelIrisBlur, commitIrisBlur } from './irisBlur.ts'
import { penFinish } from './paths.ts'
import { cancelPerspectiveWarp, commitPerspectiveWarp } from './perspectiveWarp.ts'
import { cancelPuppetWarp, commitPuppetWarp } from './puppet.ts'
import { cancelRemove, commitRemove } from './remove.ts'
import { cancelDraft, finishPolygon } from './selection.ts'
import { cancelText, commitText } from './text.ts'
import { cancelTiltShift, commitTiltShift } from './tiltShift.ts'
import { cancelTransform, commitTransform } from './transform.ts'
import { cancelWarp, commitWarp } from './warp.ts'

export type ModalId = 'transform' | 'warp' | 'puppet' | 'perspWarp' | 'caFill' | 'remove' | 'iris' | 'tiltShift' | 'fieldBlur' | 'crop' | 'perspCrop' | 'textEdit' | 'draft' | 'pen'

export interface ModalEdit {
  readonly id: ModalId
  readonly active: (s: AppState) => boolean
  readonly commit: () => void
  readonly cancel: () => void
  readonly tool?: ToolId
}

export const MODAL_EDITS: { readonly [K in ModalId]: ModalEdit } = {
  transform: { id: 'transform', active: (s) => !!s.transform, commit: commitTransform, cancel: cancelTransform },
  warp: { id: 'warp', active: (s) => !!s.warp, commit: commitWarp, cancel: cancelWarp },
  puppet: { id: 'puppet', active: (s) => !!s.puppet, commit: commitPuppetWarp, cancel: cancelPuppetWarp },
  perspWarp: { id: 'perspWarp', active: (s) => !!s.perspWarp, commit: commitPerspectiveWarp, cancel: cancelPerspectiveWarp },
  caFill: { id: 'caFill', active: (s) => !!s.caFill, commit: commitContentAwareFill, cancel: cancelContentAwareFill },
  remove: { id: 'remove', active: (s) => !!s.removeDraft && !s.removeDraft.live, commit: commitRemove, cancel: cancelRemove },
  iris: { id: 'iris', active: (s) => !!s.iris, commit: commitIrisBlur, cancel: cancelIrisBlur },
  tiltShift: { id: 'tiltShift', active: (s) => !!s.tiltShift, commit: commitTiltShift, cancel: cancelTiltShift },
  fieldBlur: { id: 'fieldBlur', active: (s) => !!s.fieldBlur, commit: commitFieldBlur, cancel: cancelFieldBlur },
  crop: { id: 'crop', active: (s) => !!s.crop, commit: commitCrop, cancel: cancelCrop, tool: 'crop' },
  perspCrop: { id: 'perspCrop', active: (s) => !!s.perspCrop, commit: commitPerspectiveCrop, cancel: () => setPerspectiveCrop(null), tool: 'perspectiveCrop' },
  textEdit: { id: 'textEdit', active: (s) => !!s.textEdit, commit: commitText, cancel: cancelText },
  draft: { id: 'draft', active: (s) => !!s.draft, commit: finishPolygon, cancel: cancelDraft },
  pen: { id: 'pen', active: (s) => s.penSubpath !== null, commit: penFinish, cancel: penFinish },
}

export const SESSION_ORDER: readonly ModalId[] = ['transform', 'warp', 'puppet', 'perspWarp', 'caFill', 'remove', 'iris', 'tiltShift', 'fieldBlur', 'textEdit', 'draft', 'pen']

export const KEY_ORDER: readonly ModalId[] = ['perspCrop', 'crop', 'fieldBlur', 'remove', 'caFill', 'perspWarp', 'puppet', 'iris', 'tiltShift', 'warp', 'transform']

export function firstModal(order: readonly ModalId[], s: AppState = store.state, accept: (m: ModalEdit) => boolean = () => true): ModalEdit | null {
  for (const id of order) {
    const m = MODAL_EDITS[id]
    if (m.active(s) && accept(m)) return m
  }
  return null
}

export function keyModal(s: AppState = store.state): ModalEdit | null {
  return firstModal(KEY_ORDER, s, (m) => !m.tool || m.tool === s.tool)
}

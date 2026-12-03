import { store, type AppState, type ToolId } from '../../state/store.ts'
import { onDocumentSwitch, setActiveDocument } from './activeDocument.ts'
import { notify } from '../../state/notify.ts'
import { caFillEdit } from '../filters/contentAwareFill.ts'
import { cancelFieldBlur, commitFieldBlur } from '../filters/fieldBlur.ts'
import { cancelCrop, commitCrop, commitPerspectiveCrop, setPerspectiveCrop } from '../image/image.ts'
import { cancelIrisBlur, commitIrisBlur } from '../filters/irisBlur.ts'
import { penFinish } from '../select/paths.ts'
import { cancelPerspectiveWarp, commitPerspectiveWarp } from '../transform/perspectiveWarp.ts'
import { cancelPuppetWarp, commitPuppetWarp } from '../transform/puppet.ts'
import { removeEdit } from '../paint/remove.ts'
import { cancelDraft, finishPolygon } from '../select/selection.ts'
import { cancelText, commitText } from '../paint/text.ts'
import { cancelTiltShift, commitTiltShift } from '../filters/tiltShift.ts'
import { cancelTransform, commitTransform } from '../transform/transform.ts'
import { cancelWarp, commitWarp } from '../transform/warp.ts'

export type ModalId =
  | 'transform'
  | 'warp'
  | 'puppet'
  | 'perspWarp'
  | 'caFill'
  | 'remove'
  | 'iris'
  | 'tiltShift'
  | 'fieldBlur'
  | 'crop'
  | 'perspCrop'
  | 'textEdit'
  | 'draft'
  | 'pen'

export interface ModalEdit {
  readonly id: ModalId
  readonly active: (s: AppState) => boolean
  readonly commit: () => void
  readonly cancel: () => void
  readonly tool?: ToolId
  readonly keys?: false
  readonly blocksSwitch?: string
}

const MODAL_EDITS: { readonly [K in ModalId]: ModalEdit } = {
  transform: { id: 'transform', active: (s) => !!s.transform, commit: commitTransform, cancel: cancelTransform },
  warp: { id: 'warp', active: (s) => !!s.warp, commit: commitWarp, cancel: cancelWarp },
  puppet: { id: 'puppet', active: (s) => !!s.puppet, commit: commitPuppetWarp, cancel: cancelPuppetWarp },
  perspWarp: { id: 'perspWarp', active: (s) => !!s.perspWarp, commit: commitPerspectiveWarp, cancel: cancelPerspectiveWarp },
  caFill: caFillEdit,
  remove: removeEdit,
  iris: { id: 'iris', active: (s) => !!s.iris, commit: commitIrisBlur, cancel: cancelIrisBlur, blocksSwitch: 'Iris Blur' },
  tiltShift: { id: 'tiltShift', active: (s) => !!s.tiltShift, commit: commitTiltShift, cancel: cancelTiltShift, blocksSwitch: 'Tilt-Shift' },
  fieldBlur: { id: 'fieldBlur', active: (s) => !!s.fieldBlur, commit: commitFieldBlur, cancel: cancelFieldBlur, blocksSwitch: 'Field Blur' },
  crop: { id: 'crop', active: (s) => !!s.crop, commit: commitCrop, cancel: cancelCrop, tool: 'crop' },
  perspCrop: { id: 'perspCrop', active: (s) => !!s.perspCrop, commit: commitPerspectiveCrop, cancel: () => setPerspectiveCrop(null), tool: 'perspectiveCrop' },
  textEdit: { id: 'textEdit', active: (s) => !!s.textEdit, commit: commitText, cancel: cancelText, keys: false },
  draft: { id: 'draft', active: (s) => !!s.draft, commit: finishPolygon, cancel: cancelDraft, keys: false },
  pen: { id: 'pen', active: (s) => s.penSubpath !== null, commit: penFinish, cancel: penFinish, keys: false },
}

const MODAL_ORDER: readonly ModalId[] = [
  'perspCrop',
  'crop',
  'fieldBlur',
  'remove',
  'caFill',
  'perspWarp',
  'puppet',
  'iris',
  'tiltShift',
  'warp',
  'transform',
  'textEdit',
  'draft',
  'pen',
]

export function activeModal(s: AppState = store.state, accept: (m: ModalEdit) => boolean = () => true): ModalEdit | null {
  for (const id of MODAL_ORDER) {
    const m = MODAL_EDITS[id]
    if (m.active(s) && accept(m)) return m
  }
  return null
}

export function anyModalEdit(s: AppState = store.state): boolean {
  return activeModal(s) !== null || Object.values(s.docUi).some((ui) => activeModal({ ...s, ...ui }) !== null)
}

export function keyModal(s: AppState = store.state): ModalEdit | null {
  return activeModal(s, (m) => m.keys !== false && (!m.tool || m.tool === s.tool))
}

export function sessionModal(s: AppState = store.state): ModalEdit | null {
  return activeModal(s, (m) => !m.tool)
}

onDocumentSwitch({ end: (all) => (all ? endAllModals() : endBlockingModals()), editing: (s) => activeModal(s) !== null })

export function workspaceOpen(s: AppState = store.state): string | null {
  return activeModal(s, (m) => !!m.blocksSwitch)?.blocksSwitch ?? (s.selectMask ? 'Select and Mask' : null)
}

export function refuseInWorkspace(verb: string): boolean {
  const name = workspaceOpen()
  if (name) notify('refusal', `Could not ${verb} while ${name} is open. Apply or cancel it first.`)
  return name !== null
}

export function transformOpen(s: AppState = store.state): string | null {
  const t = s.transform
  if (t) return t.contentAware ? 'Content-Aware Scale' : t.outline ? 'Transform Selection' : 'Free Transform'
  return s.warp ? 'Warp' : s.puppet ? 'Puppet Warp' : s.perspWarp ? 'Perspective Warp' : null
}

export function refuseInTransform(verb: string): boolean {
  const name = transformOpen()
  if (name) notify('refusal', `Could not ${verb} while ${name} is open. Apply or cancel it first.`)
  return name !== null
}

export function switchDocument(id: string): boolean {
  if (id === store.state.activeDoc) return true
  if (refuseInWorkspace('switch documents')) return false
  if (store.state.dialog) {
    notify('refusal', 'Could not switch documents while a dialog is open. Click OK or Cancel first.')
    return false
  }
  setActiveDocument(id)
  return true
}

function endBlockingModals(): void {
  for (const id of MODAL_ORDER) {
    const m = MODAL_EDITS[id]
    if (m.blocksSwitch && m.active(store.state)) m.cancel()
  }
}

export function endAllModals(): void {
  for (const id of MODAL_ORDER) {
    const m = MODAL_EDITS[id]
    if (!m.tool && m.active(store.state)) m.cancel()
  }
  if (store.state.crop || store.state.perspCrop) store.set({ crop: null, perspCrop: null })
}

import { sessionEnv } from '../../session/sessionEnv.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { guarded } from '../core/internal.ts'
import { setActiveDocument } from '../core/activeDocument.ts'
import { op, type OpArgs } from '../../model/ops.ts'
import { savePsd } from './files.ts'
import { adopt, adoptWhenReady } from '../core/view.ts'
import { notify } from '../../state/notify.ts'
import { refuseInWorkspace } from '../core/modal.ts'
import { untitledCount } from '../../formats/fileNames.ts'

let untitled = 0

export function newDocument(name: string, width: number, height: number, background: 'white' | 'transparent', profile = 'srgb'): Promise<void> {
  if (refuseInWorkspace('create a document')) return Promise.resolve()
  return guarded(async () => {
    store.set({ status: `Creating ${width} × ${height}…`, dialog: null })
    const title = name || `Untitled-${untitled + 1}`
    untitled = untitledCount(untitled, title)
    adopt(await DocumentSession.create(sessionEnv(), title, width, height, background, profile))
  }) as Promise<void>
}

export function duplicateDocument(): Promise<void> {
  const doc = store.doc
  if (!doc || refuseInWorkspace('duplicate a document')) return Promise.resolve()
  return guarded(async () => {
    adopt(await DocumentSession.duplicate(sessionEnv(), doc, `${doc.snapshot.name} copy`))
  }) as Promise<void>
}

export function nextUntitled(): string {
  return `Untitled-${untitled + 1}`
}

let pendingClose: ((choice: 'save' | 'discard' | 'cancel') => void) | null = null

export function answerSaveChanges(choice: 'save' | 'discard' | 'cancel'): void {
  const resolve = pendingClose
  pendingClose = null
  store.set({ dialog: null })
  resolve?.(choice)
}

function askSaveChanges(id: string): Promise<'save' | 'discard' | 'cancel'> {
  pendingClose?.('cancel')
  return new Promise((resolve) => {
    pendingClose = resolve
    setActiveDocument(id, () => ({ dialog: 'saveChanges' }))
  })
}

export async function closeAll(): Promise<void> {
  if (refuseInWorkspace('close documents')) return
  for (const doc of [...store.state.docs]) if (!(await closeDocument(doc.id))) return
}

export async function closeOthers(keep: string): Promise<void> {
  if (refuseInWorkspace('close documents')) return
  for (const doc of [...store.state.docs]) if (doc.id !== keep && !(await closeDocument(doc.id))) return
}

export async function closeDocument(id = store.state.activeDoc): Promise<boolean> {
  const doc = store.state.docs.find((d) => d.id === id)
  if (!doc) return true
  if (refuseInWorkspace('close a document')) return false
  if (doc.modified) {
    const choice = await askSaveChanges(doc.id)
    if (choice === 'cancel') return false
    if (choice === 'save') {
      await saveDocument()
      if (doc.modified) return false
    }
  }
  discardDocument(doc.id)
  return true
}

export function discardDocument(id: string): void {
  const doc = store.state.docs.find((d) => d.id === id)
  if (!doc) return
  const docs = store.state.docs.filter((d) => d.id !== id)
  const active = store.state.activeDoc === id
  setActiveDocument(active ? (docs[docs.length - 1]?.id ?? null) : store.state.activeDoc, () => ({ docs }), { modals: 'close' })
  doc.close()
}

export function editSmartContents(): Promise<void> {
  const parent = store.doc
  const layer = parent?.activeLayer
  if (!parent || layer?.kind !== 'smart' || refuseInWorkspace('open smart object contents')) return Promise.resolve()
  if (layer.smart?.file?.linked) {
    notify('refusal', `Could not open the contents because the linked file “${layer.smart.file.name || layer.smart.file.id}” is not available.`)
    return Promise.resolve()
  }
  return guarded(async () => {
    const { rect, bin } = await parent.readSmartSource(layer.id)
    const child = await DocumentSession.create(sessionEnv(), `${layer.name}.psb`, rect.w, rect.h, 'transparent')
    await adoptWhenReady(child, async (d) => {
      const base = d.layers[0]?.id
      const ops = [op('pixels.paste', '', { rect: { x: 0, y: 0, w: rect.w, h: rect.h }, name: layer.name }), ...(base ? [op('layer.delete', base, {})] : [])]
      await d.commit('Open Smart Object', ops, { bin })
      d.binding.smartLink = { parent: parent.binding, layer: layer.id }
    })
  }) as Promise<void>
}

export function saveDocument(): Promise<void> {
  const child = store.doc
  if (!child) return Promise.resolve()
  const link = child.binding.smartLink
  if (!link) return savePsd('save')
  const parent = store.state.docs.find((d) => d.binding === link.parent)
  if (!parent || !parent.layers.some((n) => n.id === link.layer && n.kind === 'smart')) {
    notify('refusal', 'The smart object this document came from is no longer open.')
    return Promise.resolve()
  }
  return guarded(async () => {
    const { width, height } = child.snapshot
    const bin = await child.readComposite({ x: 0, y: 0, w: width, h: height }, 0)
    await parent.commit('Edit Contents', [op('layer.smart.replace', link.layer, { w: width, h: height, binary_index: 0 })], { bin })
    child.markSaved()
    store.set({ status: `Updated ${parent.snapshot.name}` })
  }) as Promise<void>
}

export function saveDocumentAs(): Promise<void> {
  return savePsd('saveAs')
}

export function setFileInfo(info: OpArgs['document.info.set']['info']): void {
  const doc = store.doc
  if (doc) void guarded(() => doc.commit('File Info', [op('document.info.set', '', { info })]))
}

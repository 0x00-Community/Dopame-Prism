import { releaseAsset, uploadFile, type AssetRef } from '../session/assets.ts'
import { op } from '../model/ops.ts'
import { call, newId } from '../platform/rpc.ts'
import { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import type { Snapshot } from '../model/types.ts'
import { displayFactory } from '../session/displayFactory.ts'
import { guarded } from './internal.ts'
import { TempDoc } from './tempDoc.ts'
import { adopt } from './view.ts'

function stem(name: string): string {
  const dot = name.lastIndexOf('.')
  return dot > 0 ? name.slice(0, dot) : name
}

export async function pickFiles(): Promise<File[] | null> {
  const picker = (window as unknown as { showOpenFilePicker?: (o: unknown) => Promise<FileSystemFileHandle[]> }).showOpenFilePicker
  if (!picker) throw new Error('showOpenFilePicker is not available')
  try {
    const handles = await picker({
      multiple: true,
      types: [{ description: 'Images', accept: { 'image/*': ['.psd', '.png', '.jpg', '.jpeg', '.gif', '.bmp', '.tif', '.tiff'] } }],
    })
    return Promise.all(handles.map((h) => h.getFile()))
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
}

async function flattened(file: File): Promise<{ asset: AssetRef; width: number; height: number }> {
  const upload = await uploadFile(file)
  let snap: Snapshot
  try {
    snap = (await call<Snapshot>('document.open', { name: stem(file.name), asset_id: upload.asset_id, profile_policy: 'convert' }, { idempotencyKey: newId('open') })).result
  } finally {
    releaseAsset(upload)
  }
  const temp = new TempDoc(snap.document_id, snap.revision)
  try {
    const asset = await temp.export('png', { convert_srgb: true, embed_profile: false })
    return { asset, width: snap.width, height: snap.height }
  } finally {
    await temp.close()
  }
}

export function loadFilesIntoStack(align: boolean): Promise<void> {
  return guarded(async () => {
    const files = await pickFiles()
    if (!files || files.length === 0) return
    const t0 = performance.now()
    const doc = await buildStack(files, 'Untitled Stack', align)
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    store.set({ status: `Loaded ${files.length} file${files.length === 1 ? '' : 's'} into a ${doc.snapshot.width} × ${doc.snapshot.height} stack${align ? ' and aligned them' : ''} in ${seconds} s` })
  }) as Promise<void>
}

export async function buildStack(files: readonly File[], name: string, align: boolean | 'chain'): Promise<DocumentSession> {
  const images: { name: string; asset: AssetRef; width: number; height: number }[] = []
  try {
    for (const [i, file] of files.entries()) {
      store.set({ status: `Load Files into Stack: reading ${i + 1} of ${files.length} — ${file.name}` })
      images.push({ name: stem(file.name), ...(await flattened(file)) })
    }
    const width = Math.max(...images.map((m) => m.width))
    const height = Math.max(...images.map((m) => m.height))
    const doc = await DocumentSession.create(displayFactory(), name, width, height, 'transparent')
    adopt(doc)
    const blank = doc.layers[0]?.id
    for (const [i, m] of images.entries()) {
      store.set({ status: `Load Files into Stack: placing ${i + 1} of ${images.length} — ${m.name}` })
      await doc.commit('Place', [op('image.place', '', { name: m.name, x: 0, y: 0, index: doc.layers.length, asset_id: m.asset.asset_id })])
    }
    if (blank) await doc.commit('Delete Layer', [op('layer.delete', blank, {})])
    const ids = doc.layers.map((n) => n.id)
    if (align && ids.length > 1) {
      store.set({ status: 'Load Files into Stack: aligning…' })
      await doc.commit('Auto-Align Layers', [op('layers.auto_align', '', { ids, ...(align === 'chain' ? { chain: true } : {}) })])
    }
    if (ids.length > 0) doc.selectLayers(ids, ids[ids.length - 1]!)
    return doc
  } finally {
    for (const m of images) releaseAsset(m.asset)
  }
}

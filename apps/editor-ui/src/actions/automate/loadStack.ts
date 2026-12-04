import { releaseAsset, type AssetRef } from '../../session/assets.ts'
import { op } from '../../model/ops.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { displayFactory } from '../../session/displayFactory.ts'
import { guarded } from '../core/internal.ts'
import { TempDoc } from '../../session/tempDoc.ts'
import { adopt } from '../core/view.ts'
import { stem } from '../../formats/fileNames.ts'
import { pickImages } from '../../platform/fileAccess.ts'
import { notify } from '../../state/notify.ts'
import { refuseInWorkspace } from '../core/modal.ts'

export interface StackSource {
  readonly name: string
  readonly open: () => Promise<TempDoc>
}

export const fileSource = (file: File): StackSource => ({ name: stem(file.name), open: () => TempDoc.openFile(file, stem(file.name), 'convert') })

export const docSource = (doc: DocumentSession): StackSource => ({ name: stem(doc.snapshot.name), open: () => TempDoc.duplicate(doc) })

async function flattened(source: StackSource): Promise<{ asset: AssetRef; width: number; height: number }> {
  return TempDoc.use(source.open(), async (temp) => {
    const asset = await temp.export('png', { convert_srgb: true, embed_profile: false })
    return { asset, width: temp.snapshot.width, height: temp.snapshot.height }
  })
}

export function loadFilesIntoStack(align: boolean): Promise<void> {
  if (refuseInWorkspace('load files into a stack')) return Promise.resolve()
  return guarded(async () => {
    const files = await pickImages()
    if (!files || files.length === 0) return
    const t0 = performance.now()
    const doc = await buildStack(files.map(fileSource), 'Untitled Stack', align)
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    notify('info', `Loaded ${files.length} file${files.length === 1 ? '' : 's'} into a ${doc.snapshot.width} × ${doc.snapshot.height} stack${align ? ' and aligned them' : ''} in ${seconds} s`)
  }) as Promise<void>
}

export async function buildStack(sources: readonly StackSource[], name: string, align: boolean | 'chain', verb = 'Load Files into Stack'): Promise<DocumentSession> {
  const images: { name: string; asset: AssetRef; width: number; height: number }[] = []
  try {
    for (const [i, source] of sources.entries()) {
      store.set({ status: `${verb}: reading ${i + 1} of ${sources.length} — ${source.name}` })
      images.push({ name: source.name, ...(await flattened(source)) })
    }
    const width = Math.max(...images.map((m) => m.width))
    const height = Math.max(...images.map((m) => m.height))
    const doc = await DocumentSession.create(displayFactory(), name, width, height, 'transparent')
    adopt(doc)
    const blank = doc.layers[0]?.id
    for (const [i, m] of images.entries()) {
      store.set({ status: `${verb}: placing ${i + 1} of ${images.length} — ${m.name}` })
      await doc.commit('Place', [op('image.place', '', { name: m.name, x: 0, y: 0, index: doc.layers.length, asset_id: m.asset.asset_id })])
    }
    if (blank) await doc.commit('Delete Layer', [op('layer.delete', blank, {})])
    const ids = doc.layers.map((n) => n.id)
    if (align && ids.length > 1) {
      store.set({ status: `${verb}: aligning…` })
      await doc.commit('Auto-Align Layers', [op('layers.auto_align', '', { ids, ...(align === 'chain' ? { chain: true } : {}) })])
    }
    if (ids.length > 0) doc.selectLayers(ids, ids[ids.length - 1]!)
    return doc
  } finally {
    for (const m of images) releaseAsset(m.asset)
  }
}

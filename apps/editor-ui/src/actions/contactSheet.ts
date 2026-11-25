import { fontString, render, antialiasPatch, type TextSpec } from '../paint/text.ts'
import { releaseAsset, uploadFile, type AssetRef } from '../session/assets.ts'
import { op } from '../model/ops.ts'
import { call, newId } from '../platform/rpc.ts'
import { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import type { Snapshot } from '../model/types.ts'
import { displayFactory } from '../session/displayFactory.ts'
import { fitSize } from './imageProcessor.ts'
import { guarded } from './internal.ts'
import { TempDoc } from './tempDoc.ts'
import { adopt } from './view.ts'

export interface ContactSheetOptions {
  readonly width: number
  readonly height: number
  readonly columns: number
  readonly rows: number
  readonly acrossFirst: boolean
  readonly spacing: number
  readonly captions: boolean
  readonly fontSize: number
  readonly flatten: boolean
}

export interface SheetCell {
  readonly x: number
  readonly y: number
  readonly w: number
  readonly h: number
}

export function sheetCells(o: ContactSheetOptions): { cells: SheetCell[]; caption: number } {
  const gap = Math.max(0, o.spacing)
  const caption = o.captions ? Math.round(o.fontSize * 1.6) : 0
  const cw = (o.width - gap * (o.columns + 1)) / o.columns
  const ch = (o.height - gap * (o.rows + 1)) / o.rows
  const cells: SheetCell[] = []
  for (let k = 0; k < o.columns * o.rows; k++) {
    const col = o.acrossFirst ? k % o.columns : Math.floor(k / o.rows)
    const row = o.acrossFirst ? Math.floor(k / o.columns) : k % o.rows
    cells.push({ x: Math.round(gap + col * (cw + gap)), y: Math.round(gap + row * (ch + gap)), w: Math.floor(cw), h: Math.floor(ch) })
  }
  return { cells, caption }
}

function stem(name: string): string {
  const dot = name.lastIndexOf('.')
  return dot > 0 ? name.slice(0, dot) : name
}

async function pickFiles(): Promise<File[] | null> {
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

async function thumbnail(file: File, boxW: number, boxH: number): Promise<{ asset: AssetRef; width: number; height: number }> {
  const upload = await uploadFile(file)
  let snap: Snapshot
  try {
    snap = (await call<Snapshot>('document.open', { name: stem(file.name), asset_id: upload.asset_id, profile_policy: 'convert' }, { idempotencyKey: newId('open') })).result
  } finally {
    releaseAsset(upload)
  }
  const temp = new TempDoc(snap.document_id, snap.revision)
  try {
    const size = fitSize(snap.width, snap.height, boxW, boxH, true)
    const asset = await temp.export('png', { width: size.width, height: size.height, convert_srgb: true, embed_profile: false })
    return { asset, ...size }
  } finally {
    await temp.close()
  }
}

export function contactSheet(o: ContactSheetOptions): Promise<void> {
  return guarded(async () => {
    const files = await pickFiles()
    if (!files || files.length === 0) return
    const { cells, caption } = sheetCells(o)
    const perPage = cells.length
    const pages = Math.ceil(files.length / perPage)
    const t = store.state.typeSettings
    const t0 = performance.now()
    for (let page = 0; page < pages; page++) {
      const name = pages === 1 ? 'ContactSheet' : `ContactSheet-${page + 1}`
      const doc = await DocumentSession.create(displayFactory(), name, o.width, o.height, 'white')
      adopt(doc)
      const batch = files.slice(page * perPage, (page + 1) * perPage)
      for (const [i, file] of batch.entries()) {
        store.set({ status: `Contact Sheet: page ${page + 1} of ${pages}, image ${i + 1} of ${batch.length} — ${file.name}` })
        const cell = cells[i]!
        const boxH = Math.max(1, cell.h - caption)
        const thumb = await thumbnail(file, cell.w, boxH)
        try {
          const x = cell.x + Math.round((cell.w - thumb.width) / 2)
          const y = cell.y + Math.round((boxH - thumb.height) / 2)
          await doc.commit('Place', [op('image.place', '', { name: stem(file.name), x, y, index: doc.layers.length, asset_id: thumb.asset.asset_id })])
        } finally {
          releaseAsset(thumb.asset)
        }
        if (o.captions) {
          const spec: TextSpec = {
            content: stem(file.name),
            font: fontString(t.family, t.style),
            size: o.fontSize,
            color: [0, 0, 0],
            x: cell.x,
            y: cell.y + boxH + Math.round(o.fontSize * 0.25),
            align: 'center',
            leading: Math.round(o.fontSize * 1.2),
            ...antialiasPatch('sharp'),
            box: { w: cell.w, h: caption },
          }
          const { rect, rgba } = render(spec)
          await doc.commit('Type Layer', [op('text.create', '', { name: spec.content.slice(0, 40), text: spec, rect, index: doc.layers.length, binary_index: 0 })], { bin: rgba })
        }
      }
      const top = doc.layers.filter((n) => n.parent_id === null).reverse()
      if (o.flatten && top.length > 1) {
        await doc.commit('Flatten Image', [op('layer.merge', top[0]!.id, { with: top.slice(1).map((n) => n.id), background: [255, 255, 255], name: 'Background' })])
      }
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    store.set({ status: `Contact Sheet: ${files.length} image${files.length === 1 ? '' : 's'} on ${pages} page${pages === 1 ? '' : 's'} in ${seconds} s` })
  }) as Promise<void>
}

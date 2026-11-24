import { downloadAsset, releaseAsset, uploadFile, type AssetRef } from '../assets.ts'
import { op, type EditOp } from '../ops.ts'
import { call, newId } from '../rpc.ts'
import type { DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import type { Receipt, Snapshot } from '../types.ts'
import { guarded } from './internal.ts'

export function fitSize(w: number, h: number, maxW: number, maxH: number, enlarge: boolean): { width: number; height: number } {
  let k = Math.min(maxW / w, maxH / h)
  if (!enlarge) k = Math.min(k, 1)
  return { width: Math.max(1, Math.round(w * k)), height: Math.max(1, Math.round(h * k)) }
}

export interface ProcessorTarget {
  readonly enabled: boolean
  readonly resize: boolean
  readonly width: number
  readonly height: number
}

export interface ProcessorOptions {
  readonly source: 'open' | 'files'
  readonly jpeg: ProcessorTarget & { readonly quality: number; readonly toSrgb: boolean }
  readonly psd: ProcessorTarget
  readonly tiff: ProcessorTarget
  readonly icc: boolean
  readonly copyright: string
}

type Source = { readonly name: string; readonly load: () => Promise<Snapshot> }

const FORMATS = [
  { key: 'jpeg', format: 'jpeg', folder: 'JPEG', ext: 'jpg' },
  { key: 'tiff', format: 'tiff', folder: 'TIFF', ext: 'tif' },
  { key: 'psd', format: 'psd', folder: 'PSD', ext: 'psd' },
] as const

function baseName(name: string): string {
  const dot = name.lastIndexOf('.')
  return (dot > 0 ? name.slice(0, dot) : name).replace(/[\\/:*?"<>|\u0000-\u001f]+/g, '_').trim() || 'Untitled'
}

function openSources(docs: readonly DocumentSession[]): Source[] {
  return docs.map((d) => ({
    name: d.snapshot.name,
    load: async () => (await call<Snapshot>('document.duplicate', { document_id: d.id, name: d.snapshot.name }, { idempotencyKey: newId('duplicate') })).result,
  }))
}

function fileSources(files: readonly File[]): Source[] {
  return files.map((f) => ({
    name: f.name,
    load: async () => {
      const asset = await uploadFile(f)
      try {
        const payload = { name: baseName(f.name), asset_id: asset.asset_id, profile_policy: 'keep' }
        return (await call<Snapshot>('document.open', payload, { idempotencyKey: newId('open') })).result
      } finally {
        releaseAsset(asset)
      }
    },
  }))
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

async function pickFolder(): Promise<FileSystemDirectoryHandle | null> {
  const picker = (window as unknown as { showDirectoryPicker?: (o: unknown) => Promise<FileSystemDirectoryHandle> }).showDirectoryPicker
  if (!picker) throw new Error('showDirectoryPicker is not available')
  try {
    return await picker({ mode: 'readwrite' })
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
}

class TempDoc {
  constructor(
    readonly id: string,
    public revision: number,
  ) {}

  async commit(label: string, operations: readonly EditOp[]): Promise<void> {
    const transaction = {
      schema_version: '1.0',
      transaction_id: newId('tx'),
      document_id: this.id,
      expected_revision: this.revision,
      origin: 'human',
      label,
      policy: { principal: 'user', scopes: ['document:write'], approved: true },
      operations,
    }
    const reply = await call<Receipt>('edit.commit', { document_id: this.id, transaction }, { idempotencyKey: transaction.transaction_id })
    this.revision = reply.result.revision
  }

  async export(format: string, options: Record<string, unknown>): Promise<AssetRef> {
    return (await call<AssetRef>('document.export', { document_id: this.id, format, ...options }, { idempotencyKey: newId('export') })).result
  }

  close(): Promise<unknown> {
    return call('document.close', { document_id: this.id }).catch(() => undefined)
  }
}

async function write(dir: FileSystemDirectoryHandle, name: string, asset: AssetRef): Promise<void> {
  const handle = await dir.getFileHandle(name, { create: true })
  const writable = await handle.createWritable()
  try {
    await downloadAsset(asset, (bytes) => writable.write(bytes as Uint8Array<ArrayBuffer>))
  } catch (error) {
    await writable.abort().catch(() => undefined)
    throw error
  }
  await writable.close()
}

export function runImageProcessor(o: ProcessorOptions): Promise<void> {
  return guarded(async () => {
    let sources: Source[]
    if (o.source === 'open') {
      sources = openSources(store.state.docs)
    } else {
      const files = await pickFiles()
      if (!files) return
      sources = fileSources(files)
    }
    if (sources.length === 0) return
    const root = await pickFolder()
    if (!root) return
    const folders = new Map<string, FileSystemDirectoryHandle>()
    const folder = async (name: string) => {
      const known = folders.get(name)
      if (known) return known
      const made = await root.getDirectoryHandle(name, { create: true })
      folders.set(name, made)
      return made
    }
    let written = 0
    const used = new Map<string, number>()
    const unique = (name: string) => {
      const key = name.toLowerCase()
      const n = (used.get(key) ?? 0) + 1
      used.set(key, n)
      return n === 1 ? name : `${name}-${n}`
    }
    const t0 = performance.now()
    for (const [i, source] of sources.entries()) {
      store.set({ status: `Image Processor: ${i + 1} of ${sources.length} — ${source.name}` })
      const stem = unique(baseName(source.name))
      const snap = await source.load()
      const doc = new TempDoc(snap.document_id, snap.revision)
      try {
        if (o.copyright.trim()) {
          const info = { ...(snap.info ?? {}), copyright_status: 'copyrighted' as const, copyright_notice: o.copyright.trim() }
          await doc.commit('Copyright', [op('document.info.set', '', { info })])
        }
        for (const f of FORMATS) {
          const target = o[f.key]
          if (!target.enabled) continue
          const size = target.resize ? fitSize(snap.width, snap.height, target.width, target.height, true) : { width: snap.width, height: snap.height }
          let options: Record<string, unknown>
          if (f.format === 'psd') {
            if (size.width !== snap.width || size.height !== snap.height) {
              await doc.commit('Image Size', [op('image.resize', '', { width: size.width, height: size.height, resample: 'bicubic' })])
            }
            options = {}
          } else {
            options = {
              width: size.width,
              height: size.height,
              convert_srgb: f.format === 'jpeg' && o.jpeg.toSrgb,
              embed_profile: o.icc,
              ...(f.format === 'jpeg' ? { quality: o.jpeg.quality } : {}),
            }
          }
          const asset = await doc.export(f.format, options)
          try {
            await write(await folder(f.folder), `${stem}.${f.ext}`, asset)
            written += 1
          } finally {
            releaseAsset(asset)
          }
        }
      } finally {
        await doc.close()
      }
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    store.set({ status: `Image Processor wrote ${written} file${written === 1 ? '' : 's'} for ${sources.length} image${sources.length === 1 ? '' : 's'} to ${root.name} in ${seconds} s` })
  }) as Promise<void>
}

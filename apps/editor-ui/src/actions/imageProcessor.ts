import { releaseAsset, uploadFile } from '../session/assets.ts'
import { op } from '../model/ops.ts'
import { call, newId } from '../platform/rpc.ts'
import type { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import type { Snapshot } from '../model/types.ts'
import { guarded } from './internal.ts'
import { pickFolder, TempDoc, writeAsset } from './tempDoc.ts'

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
            await writeAsset(await folder(f.folder), `${stem}.${f.ext}`, asset)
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

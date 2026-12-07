import { op } from '../../model/ops.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { guarded } from '../core/internal.ts'
import { TempDoc } from '../../session/tempDoc.ts'
import { pickFolder, pickImages } from '../../platform/fileAccess.ts'
import { safeStem, uniqueNamer } from '../../formats/fileNames.ts'
import { notify } from '../../state/notify.ts'
import { ExportLog, FolderWrites } from '../document/fileWrites.ts'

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

type Source = { readonly name: string; readonly load: () => Promise<TempDoc> }

const FORMATS = [
  { key: 'jpeg', format: 'jpeg', folder: 'JPEG', ext: 'jpg' },
  { key: 'tiff', format: 'tiff', folder: 'TIFF', ext: 'tif' },
  { key: 'psd', format: 'psd', folder: 'PSD', ext: 'psd' },
] as const

function openSources(docs: readonly DocumentSession[]): Source[] {
  return docs.map((d) => ({ name: d.snapshot.name, load: () => TempDoc.duplicate(d) }))
}

function fileSources(files: readonly File[]): Source[] {
  return files.map((f) => ({ name: f.name, load: () => TempDoc.openFile(f, safeStem(f.name), 'keep') }))
}

export function runImageProcessor(o: ProcessorOptions): Promise<void> {
  return guarded(async () => {
    let sources: Source[]
    if (o.source === 'open') {
      sources = openSources(store.state.docs)
    } else {
      const files = await pickImages()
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
    const out = new FolderWrites()
    const log = new ExportLog()
    const unique = uniqueNamer()
    const t0 = performance.now()
    for (const [i, source] of sources.entries()) {
      store.set({ status: `Image Processor: ${i + 1} of ${sources.length} — ${source.name}` })
      const stem = unique(safeStem(source.name))
      await TempDoc.use(source.load(), async (doc) => {
        const snap = doc.snapshot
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
          const file = await out.file(await folder(f.folder), `${stem}.${f.ext}`)
          if (!file) continue
          log.record(file.name, await doc.exportTo(file, f.format, options))
          written += 1
        }
      })
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    notify('info', `Image Processor wrote ${written} file${written === 1 ? '' : 's'} for ${sources.length} image${sources.length === 1 ? '' : 's'} to ${root.name} in ${seconds} s${log.note()}${out.note()}`)
  }) as Promise<void>
}

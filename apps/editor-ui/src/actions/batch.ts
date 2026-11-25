import { releaseAsset, uploadFile } from '../session/assets.ts'
import { discardDocument } from './documents.ts'
import { displayFactory } from '../session/displayFactory.ts'
import { guarded } from './internal.ts'
import { buildPdf } from './files.ts'
import { buildSvg } from './svgExport.ts'
import { pickFolder, writeAsset } from './tempDoc.ts'
import { adopt } from './view.ts'
import { playSteps } from './macros.ts'
import { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import type { ExportFormat } from '../model/types.ts'

export interface BatchOptions {
  readonly setId: string
  readonly macroId: string
  readonly source: 'open' | 'files'
  readonly destination: 'none' | 'folder'
  readonly format: ExportFormat | 'svg' | 'pdf'
  readonly quality: number
  readonly errors: 'stop' | 'log'
}

const EXTENSIONS: Record<ExportFormat | 'svg' | 'pdf', string> = { png: 'png', jpeg: 'jpg', gif: 'gif', tiff: 'tif', bmp: 'bmp', psd: 'psd', svg: 'svg', pdf: 'pdf' }

function baseName(name: string): string {
  const dot = name.lastIndexOf('.')
  return (dot > 0 ? name.slice(0, dot) : name).replace(/[\\/:*?"<>|\u0000-\u001f]+/g, '_').trim() || 'Untitled'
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

async function openFile(file: File): Promise<DocumentSession> {
  const asset = await uploadFile(file)
  try {
    const prefs = store.state.prefs
    const policy = prefs.rgbPolicy === 'convert' ? 'convert' : prefs.rgbPolicy === 'off' ? 'discard' : 'keep'
    const { session } = await DocumentSession.openAsset(displayFactory(), baseName(file.name), asset, policy)
    adopt(session)
    return session
  } finally {
    releaseAsset(asset)
  }
}

export function runBatch(o: BatchOptions): Promise<void> {
  return guarded(async () => {
    const set = store.state.macros.find((s) => s.id === o.setId)
    const macro = set?.macros.find((m) => m.id === o.macroId)
    if (!set || !macro || store.state.macroPlaying || store.state.macroRecording) return
    const steps = macro.steps.filter((st) => st.enabled)
    let items: { name: string; get: () => Promise<DocumentSession>; opened: boolean }[]
    if (o.source === 'open') {
      items = store.state.docs.map((d) => ({
        name: d.snapshot.name,
        opened: false,
        get: async () => {
          store.set({ activeDoc: d.id })
          return d
        },
      }))
    } else {
      const files = await pickFiles()
      if (!files) return
      items = files.map((f) => ({ name: f.name, opened: true, get: () => openFile(f) }))
    }
    if (items.length === 0) return
    const dir = o.destination === 'folder' ? await pickFolder() : null
    if (o.destination === 'folder' && !dir) return
    const used = new Map<string, number>()
    const failures: string[] = []
    let done = 0
    let saved = 0
    const t0 = performance.now()
    store.set({ macroPlaying: macro.id })
    try {
      for (const [i, item] of items.entries()) {
        if (store.state.macroPlaying !== macro.id) {
          failures.push('stopped by the user')
          break
        }
        store.set({ status: `Batch "${macro.name}": ${i + 1} of ${items.length} — ${item.name}` })
        let doc: DocumentSession | null = null
        try {
          doc = await item.get()
          const error = await playSteps(set, macro, steps)
          if (error) throw new Error(error)
          await doc.idle()
          if (dir) {
            const stem = baseName(doc.snapshot.name)
            const n = (used.get(stem.toLowerCase()) ?? 0) + 1
            used.set(stem.toLowerCase(), n)
            const file = `${n === 1 ? stem : `${stem}-${n}`}.${EXTENSIONS[o.format]}`
            if (o.format === 'svg' || o.format === 'pdf') {
              const data = o.format === 'svg' ? (await buildSvg(doc)).svg : await buildPdf(doc, o.quality)
              const handle = await dir.getFileHandle(file, { create: true })
              const writable = await handle.createWritable()
              await writable.write(data as string | Uint8Array<ArrayBuffer>)
              await writable.close()
              saved += 1
            } else {
              const asset = await doc.exportAsset(o.format, o.quality, o.format === 'psd' ? {} : { convert_srgb: false, embed_profile: true })
              try {
                await writeAsset(dir, file, asset)
                saved += 1
              } finally {
                releaseAsset(asset)
              }
            }
          }
          done += 1
        } catch (error) {
          failures.push(`${item.name}: ${(error as Error).message}`)
          if (o.errors === 'stop') break
        } finally {
          if (doc && item.opened && dir) discardDocument(doc.id)
        }
      }
    } finally {
      store.set({ macroPlaying: null })
    }
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    const head = `Batch "${macro.name}" processed ${done} of ${items.length} image${items.length === 1 ? '' : 's'}${dir ? `, saved ${saved} to ${dir.name}` : ''} in ${seconds} s`
    store.set({ status: failures.length ? `${head}; ${failures.length} error${failures.length === 1 ? '' : 's'}: ${failures.join(' · ')}` : `${head}.` })
  }) as Promise<void>
}

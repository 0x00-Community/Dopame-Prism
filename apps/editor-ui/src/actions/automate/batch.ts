import { releaseAsset, saveAsset, uploadFile } from '../../session/assets.ts'
import { ExportLog, FolderWrites } from '../document/fileWrites.ts'
import { discardDocument } from '../document/documents.ts'
import { sessionEnv } from '../../session/sessionEnv.ts'
import { guarded } from '../core/internal.ts'
import { buildPdf } from '../document/files.ts'
import { buildSvg } from '../export/svgExport.ts'
import { pickFolder, pickImages, writeBytes } from '../../platform/fileAccess.ts'
import { adopt } from '../core/view.ts'
import { setActiveDocument } from '../core/activeDocument.ts'
import { anyModalEdit, refuseInWorkspace } from '../core/modal.ts'
import { playSteps } from './macros.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import type { ExportFormat } from '../../model/types.ts'
import { EXTENSION, safeStem, uniqueNamer } from '../../formats/fileNames.ts'
import { pdfReport } from '../../formats/pdf.ts'
import { bitDepth } from '../../model/colorProfile.ts'
import { notify } from '../../state/notify.ts'

export interface BatchOptions {
  readonly setId: string
  readonly macroId: string
  readonly source: 'open' | 'files'
  readonly destination: 'none' | 'folder'
  readonly format: ExportFormat | 'svg' | 'pdf'
  readonly quality: number
  readonly errors: 'stop' | 'log'
}

async function openFile(file: File): Promise<DocumentSession> {
  const asset = await uploadFile(file)
  try {
    const prefs = store.state.prefs
    const policy = prefs.rgbPolicy === 'convert' ? 'convert' : prefs.rgbPolicy === 'off' ? 'discard' : 'keep'
    const { session } = await DocumentSession.openAsset(sessionEnv(), safeStem(file.name), asset, policy)
    adopt(session)
    return session
  } finally {
    releaseAsset(asset)
  }
}

export function runBatch(o: BatchOptions): Promise<void> {
  if (refuseInWorkspace('run a batch')) return Promise.resolve()
  return guarded(async () => {
    const set = store.state.macros.find((s) => s.id === o.setId)
    const macro = set?.macros.find((m) => m.id === o.macroId)
    if (!set || !macro || store.state.macroPlaying || store.state.macroRecording) return
    const steps = macro.steps.filter((st) => st.enabled)
    let items: { name: string; get: () => Promise<DocumentSession>; opened: boolean }[]
    if (o.source === 'open') {
      const front = anyModalEdit()
      items = store.state.docs.map((d) => ({
        name: d.snapshot.name,
        opened: false,
        get: async () => {
          if (front) setActiveDocument(d.id, () => ({}), { modals: 'end' })
          return d
        },
      }))
    } else {
      const files = await pickImages()
      if (!files) return
      items = files.map((f) => ({ name: f.name, opened: true, get: () => openFile(f) }))
    }
    if (items.length === 0) return
    const dir = o.destination === 'folder' ? await pickFolder() : null
    if (o.destination === 'folder' && !dir) return
    const unique = uniqueNamer()
    const out = new FolderWrites()
    const log = new ExportLog()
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
          const error = await playSteps(set, macro, steps, doc)
          if (error) throw new Error(error)
          await doc.idle()
          if (dir) {
            const file = await out.file(dir, `${unique(safeStem(doc.snapshot.name))}.${EXTENSION[o.format]}`)
            const format = o.format
            if (file && (format === 'svg' || format === 'pdf')) {
              const data = format === 'svg' ? (await buildSvg(doc)).svg : await buildPdf(doc, o.quality)
              await writeBytes(file, data)
              log.record(file.name, { export_report: format === 'pdf' ? pdfReport(bitDepth(doc.snapshot.color)) : null })
              saved += 1
            } else if (file && format !== 'svg' && format !== 'pdf') {
              const asset = await doc.exportAsset(format, o.quality, format === 'psd' ? {} : { convert_srgb: false, embed_profile: true })
              try {
                await saveAsset(file, asset)
                log.record(file.name, asset)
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
    const head = `Batch "${macro.name}" processed ${done} of ${items.length} image${items.length === 1 ? '' : 's'}${dir ? `, saved ${saved} to ${dir.name}` : ''} in ${seconds} s${log.note()}`
    notify('info', `${failures.length ? `${head}; ${failures.length} error${failures.length === 1 ? '' : 's'}: ${failures.join(' · ')}` : head}${out.note()}${failures.length || out.kept.length ? '' : '.'}`)
  }) as Promise<void>
}

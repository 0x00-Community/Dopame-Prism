import { CANVAS_MAX_AREA, canvasMaxSide } from '../../platform/canvasLimits.ts'
import { jpegPdf, pdfReport, tiffIcc } from '../../formats/pdf.ts'
import { bitDepth, type ProfilePolicy, type ProfileProbe } from '../../model/colorProfile.ts'
import { writtenText, type WrittenFormat } from '../../model/exportOutcome.ts'
import { askProfilePolicy } from './profiles.ts'
import { askRawLayout } from './rawFile.ts'
import { isRawName, rawWire } from '../../model/rawLayout.ts'
import { readAsset, releaseAsset, saveAsset, uploadFile, type AssetRef } from '../../session/assets.ts'
import { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import type { CompatReport, ExportFormat, LayerNode } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { adopt } from '../core/view.ts'
import { sessionEnv } from '../../session/sessionEnv.ts'
import { EXTENSION, fileSafe, formatLabel, formatOfName, stem, stripImageExtension } from '../../formats/fileNames.ts'
import { writeAccess, pickFile, pickFileHandle, pickFolder, pickSaveHandle, type FileType } from '../../platform/fileAccess.ts'
import { layeredFormat, retryAfterFailure, saveTarget, sourceFormat, type LayeredFormat, type SaveTarget } from '../../model/saveTarget.ts'
import { notify } from '../../state/notify.ts'
import { copyName, freshSaveState, retarget } from '../../model/saveFlow.ts'
import { askSavePrecheck, ExportLog, FolderWrites, logPrecheck, targetFacts, writeBytesCopy, writeCopy } from './fileWrites.ts'
import { runSave } from './saveFlow.ts'
import { refuseInWorkspace } from '../core/modal.ts'

const IMAGE_TYPES = [
  {
    description: 'Images (PSD, PSB, PNG, JPEG, GIF, BMP, TIFF, Targa, Portable Bit Map, Photoshop Raw, SVG)',
    accept: {
      'image/vnd.adobe.photoshop': ['.psd', '.psb'],
      'image/png': ['.png'],
      'image/jpeg': ['.jpg', '.jpeg'],
      'image/gif': ['.gif'],
      'image/bmp': ['.bmp'],
      'image/tiff': ['.tif', '.tiff'],
      'image/x-tga': ['.tga', '.vda', '.icb', '.vst'],
      'image/x-portable-anymap': ['.pbm', '.pgm', '.ppm', '.pnm', '.pam'],
      'application/octet-stream': ['.raw'],
      'image/svg+xml': ['.svg'],
    },
  },
]
const EXPORT_TYPES = {
  png: { description: 'PNG image', accept: { 'image/png': ['.png'] } },
  jpeg: { description: 'JPEG image', accept: { 'image/jpeg': ['.jpg'] } },
  gif: { description: 'GIF image', accept: { 'image/gif': ['.gif'] } },
  tiff: { description: 'TIFF image', accept: { 'image/tiff': ['.tif', '.tiff'] } },
  bmp: { description: 'BMP image', accept: { 'image/bmp': ['.bmp'] } },
  psd: { description: 'Photoshop document', accept: { 'image/vnd.adobe.photoshop': ['.psd'] } },
  psb: { description: 'Large Document Format', accept: { 'image/vnd.adobe.photoshop': ['.psb'] } },
  tga: { description: 'Targa', accept: { 'image/x-tga': ['.tga'] } },
  pbm: { description: 'Portable Bit Map', accept: { 'image/x-portable-bitmap': ['.pbm'] } },
  pgm: { description: 'Portable Gray Map', accept: { 'image/x-portable-graymap': ['.pgm'] } },
  ppm: { description: 'Portable Pixel Map', accept: { 'image/x-portable-pixmap': ['.ppm'] } },
  pam: { description: 'Portable Any Map', accept: { 'image/x-portable-arbitrarymap': ['.pam'] } },
  raw: { description: 'Photoshop Raw', accept: { 'application/octet-stream': ['.raw'] } },
}
const PDF_TYPE: FileType = { description: 'Photoshop PDF', accept: { 'application/pdf': ['.pdf'] } }

function fileBase(doc: DocumentSession): string {
  return doc.binding.source ? stem(doc.binding.source.name) : doc.snapshot.name
}

function showCompat(file: string, action: 'open' | 'save', report: CompatReport | null | undefined, format = formatOfName(file)): void {
  if (report && (report.degraded.length > 0 || report.lost.length > 0)) store.set({ dialog: 'compat', compat: { file, action, format, report } })
}

let svgNote: string | null = null

function showSvgNote(): void {
  if (svgNote) store.set({ status: svgNote })
  svgNote = null
}

export async function rasterizeSvg(file: File): Promise<File> {
  const url = URL.createObjectURL(new Blob([await file.text()], { type: 'image/svg+xml' }))
  try {
    const img = new Image()
    img.src = url
    await img.decode()
    const nw = Math.max(1, img.naturalWidth || 1024)
    const nh = Math.max(1, img.naturalHeight || 1024)
    const max = canvasMaxSide()
    const fit = Math.min(1, max / Math.max(nw, nh), Math.sqrt(CANVAS_MAX_AREA / (nw * nh)))
    const w = Math.max(1, Math.round(nw * fit))
    const h = Math.max(1, Math.round(nh * fit))
    svgNote = fit < 1 ? `${file.name} is ${Math.round(nw)} × ${Math.round(nh)}; rasterized at ${w} × ${h} (the largest 2D canvas this runtime reads back is ${max} px a side, ${CANVAS_MAX_AREA / 2 ** 20} Mpx)` : null
    const canvas = document.createElement('canvas')
    canvas.width = w
    canvas.height = h
    canvas.getContext('2d')!.drawImage(img, 0, 0, w, h)
    const blob = await new Promise<Blob | null>((resolve) => canvas.toBlob(resolve, 'image/png'))
    if (!blob) throw new Error(`could not rasterize ${file.name}`)
    return new File([blob], file.name.replace(/\.svg$/i, '.png'), { type: 'image/png' })
  } finally {
    URL.revokeObjectURL(url)
  }
}

function isSvg(file: File): boolean {
  return /\.svg$/i.test(file.name) || file.type === 'image/svg+xml'
}

async function pickImage(): Promise<File | null> {
  const file = await pickFile(IMAGE_TYPES)
  if (!file) return null
  return isSvg(file) ? await rasterizeSvg(file) : file
}

function mib(bytes: number): string {
  return `${(bytes / 2 ** 20).toFixed(bytes < 10 * 2 ** 20 ? 1 : 0)} MiB`
}

function progress(verb: string, name: string): (done: number, total: number) => void {
  return (done, total) => store.set({ status: `${verb} ${name}… ${Math.floor((done / Math.max(1, total)) * 100)}% of ${mib(total)}` })
}

export function openImage(): Promise<void> {
  if (refuseInWorkspace('open a document')) return Promise.resolve()
  return guarded(async () => {
    const picked = await pickFileHandle(IMAGE_TYPES)
    if (!picked) return
    const raw = isRawName(picked.file.name) ? await askRawLayout(picked.file.name, picked.file.size) : null
    if (isRawName(picked.file.name) && !raw) return
    const file = isSvg(picked.file) ? await rasterizeSvg(picked.file) : picked.file
    store.set({ status: `Reading ${file.name}…` })
    const asset = await uploadFile(file, progress('Reading', file.name))
    try {
      const probe: ProfileProbe = raw ? { embedded: false } : await DocumentSession.probeProfile(asset)
      const prefs = store.state.prefs
      const preferred: ProfilePolicy = prefs.rgbPolicy === 'convert' ? 'convert' : prefs.rgbPolicy === 'off' ? 'discard' : 'keep'
      let policy: ProfilePolicy = 'keep'
      if (probe.embedded && probe.supported && !probe.srgb && !prefs.askMismatch) {
        policy = preferred
      } else if (probe.embedded && probe.supported && !probe.srgb) {
        const chosen = await askProfilePolicy(file.name, probe.name ?? '')
        if (!chosen) {
          store.set({ status: '' })
          return
        }
        policy = chosen
      }
      store.set({ status: `Decoding ${file.name}…` })
      const { session, report, profile } = await DocumentSession.openAsset(sessionEnv(), stripImageExtension(file.name), asset, policy, raw ? rawWire(raw) : undefined)
      session.binding.source = { name: picked.file.name, format: sourceFormat(picked.file.name), handle: picked.handle }
      session.binding.saving = freshSaveState(picked.handle, report)
      adopt(session)
      showSvgNote()
      if (profile?.action === 'ignored') store.set({ status: `Embedded profile ignored: ${profile.reason ?? 'unsupported'}` })
      showCompat(file.name, 'open', report)
    } catch (error) {
      store.set({ status: '' })
      throw error
    } finally {
      releaseAsset(asset)
    }
  }) as Promise<void>
}

export function placeImage(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const file = await pickImage()
    if (!file) return
    const asset = await uploadFile(file, progress('Reading', file.name))
    try {
      const index = doc.layers.findIndex((l) => l.id === doc.activeLayerId) + 1
      // Named by content, so the same edit can be sent again after an image engine restart (docs/native.md §6.120).
      await doc.commit('Place Embedded', [op('image.place', '', { name: stripImageExtension(file.name), x: 0, y: 0, index, asset_sha256: asset.sha256, asset_size: asset.size })], {
        sources: [{ sha256: asset.sha256, size: asset.size, file }],
      })
      store.set({ status: '' })
      showSvgNote()
    } catch (error) {
      store.set({ status: '' })
      throw error
    } finally {
      releaseAsset(asset)
    }
  }) as Promise<void>
}

export type FlatFormat = Exclude<ExportFormat, 'psd' | 'psb'>

type ExportAsset = AssetRef & { readonly export_report?: CompatReport; readonly written?: WrittenFormat }

function written(name: string, asset: ExportAsset): string {
  const text = writtenText(asset.written)
  if (text) console.info(`[export] wrote ${name}: ${text}`)
  return text ? `${text}, ` : ''
}

function copyAsset(doc: DocumentSession, handle: FileSystemFileHandle, format: ExportFormat, encode: () => Promise<ExportAsset>) {
  store.set({ status: `Encoding ${handle.name}…` })
  return writeCopy({
    doc,
    handle,
    label: formatLabel(format),
    types: [EXPORT_TYPES[format]],
    encode,
    write: (h, asset) => saveAsset(h, asset, progress('Writing', h.name)),
    release: releaseAsset,
  })
}

export function exportImage(format: FlatFormat): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const handle = await pickSaveHandle(`${fileBase(doc)}.${EXTENSION[format]}`, [EXPORT_TYPES[format]])
    if (!handle) return
    const done = await copyAsset(doc, handle, format, () => doc.exportAsset(format))
    if (done) notify('info', `Exported ${done.handle.name} (${written(done.handle.name, done.asset)}${mib(done.asset.size)})`)
  }) as Promise<void>
}

async function writePsd(doc: DocumentSession, handle: FileSystemFileHandle): Promise<void> {
  store.set({ status: `Encoding ${handle.name}…` })
  const at = doc.savePoint()
  const format = layeredFormat(handle.name)
  const saving = doc.binding.saving
  const outcome = await runSave(
    { target: handle, kind: 'save', history: saving.history },
    {
      encode: () => doc.exportAsset(format),
      identify: (h) => targetFacts(doc, h),
      ask: (q) => {
        logPrecheck(q.target.name, q.precheck)
        return askSavePrecheck(q.target.name, formatLabel(format), q.kind, q.replaces, q.precheck)
      },
      pickCopy: (from) => pickSaveHandle(copyName(from.name), [EXPORT_TYPES[format]], from),
      write: async (h, asset) => {
        console.info(`[save] write ${h.name} ${asset.sha256}`)
        await saveAsset(h, asset, progress('Writing', h.name))
      },
      release: releaseAsset,
    },
  )
  if (outcome.kind === 'cancelled') {
    console.info(`[save] cancelled ${handle.name}`)
    store.set({ status: '' })
    return
  }
  if (outcome.kind === 'copied') {
    doc.binding.saving = { ...retarget(doc.binding.saving, outcome.facts, outcome.handle), history: outcome.history }
    notify('info', `Saved a copy as ${outcome.handle.name} (${mib(outcome.asset.size)})`)
    return
  }
  doc.binding.source = { name: handle.name, format, handle }
  doc.binding.saving = { ...retarget(saving, outcome.facts, handle), savedTo: handle, history: outcome.history }
  doc.markSaved(at)
  notify('info', `Saved ${handle.name} (${mib(outcome.asset.size)})`)
}

function reasonOf(error: unknown): string {
  const e = error as { name?: string; message?: string } | null
  return e?.message || e?.name || String(error)
}

export function savePsd(command: 'save' | 'saveAs'): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const source = doc.binding.source
    const access = command === 'save' && source && source.format !== 'flat' ? await writeAccess(source.handle) : 'readOnly'
    let target: SaveTarget = saveTarget({ command, docName: doc.snapshot.name, smartChild: false, source, access })
    if (target.kind === 'inPlace' && source) {
      console.info(`[save] in place ${source.name}`)
      try {
        return await writePsd(doc, source.handle)
      } catch (error) {
        target = retryAfterFailure(source, reasonOf(error))
      }
    }
    if (target.kind !== 'ask') return
    console.info(`[save] ask ${target.suggestedName}${target.reason ? `: ${target.reason}` : ''}`)
    if (target.reason) notify('info', target.reason)
    const first: LayeredFormat = layeredFormat(target.suggestedName)
    const handle = await pickSaveHandle(target.suggestedName, [EXPORT_TYPES[first], EXPORT_TYPES[first === 'psd' ? 'psb' : 'psd']], source?.handle)
    if (!handle) return
    await writePsd(doc, handle)
  }) as Promise<void>
}

export interface ExportOptions {
  readonly format: 'png' | 'jpeg' | 'gif'
  readonly quality: number
  readonly width: number
  readonly height: number
  readonly transparency: boolean
  readonly convertSrgb: boolean
  readonly embedProfile: boolean
}

export function exportWithOptions(o: ExportOptions): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const handle = await pickSaveHandle(`${fileBase(doc)}.${EXTENSION[o.format]}`, [EXPORT_TYPES[o.format]])
    if (!handle) return
    const done = await copyAsset(doc, handle, o.format, () =>
      doc.exportAsset(o.format, o.quality, {
        width: o.width,
        height: o.height,
        convert_srgb: o.convertSrgb,
        embed_profile: o.embedProfile,
        ...((o.format === 'png' || o.format === 'gif') && !o.transparency ? { matte: [255, 255, 255] as const } : {}),
      }),
    )
    if (done) notify('info', `Exported ${done.handle.name} (${written(done.handle.name, done.asset)}${o.width} × ${o.height}, ${mib(done.asset.size)})`)
  }) as Promise<void>
}

type CopyOptions = Parameters<DocumentSession['exportAsset']>[2]

export function saveCopy(format: ExportFormat | 'pdf', quality: number, embedProfile: boolean, extra: CopyOptions = {}): Promise<void> {
  if (format === 'pdf') return savePdfCopy(quality)
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const handle = await pickSaveHandle(`${fileBase(doc)} copy.${EXTENSION[format]}`, [EXPORT_TYPES[format]])
    if (!handle) return
    const done = await copyAsset(doc, handle, format, () =>
      doc.exportAsset(format, quality, format === 'psd' || format === 'psb' ? {} : { convert_srgb: false, embed_profile: embedProfile, ...extra }),
    )
    if (done) notify('info', `Saved a copy as ${done.handle.name} (${written(done.handle.name, done.asset)}${mib(done.asset.size)})`)
  }) as Promise<void>
}

export interface LayerExportOptions {
  readonly prefix: string
  readonly format: Exclude<ExportFormat, 'psd'>
  readonly quality: number
  readonly visibleOnly: boolean
  readonly trim: boolean
  readonly embedProfile: boolean
}

export function exportableLayers(nodes: readonly LayerNode[], visibleOnly: boolean): LayerNode[] {
  const byId = new Map(nodes.map((n) => [n.id, n]))
  const shown = (n: LayerNode): boolean => n.visible && (n.parent_id === null || shown(byId.get(n.parent_id) ?? n))
  return nodes.filter((n) => n.kind !== 'group' && (!visibleOnly || shown(n))).reverse()
}

export function exportLayersToFiles(o: LayerExportOptions): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const dir = await pickFolder()
    if (!dir) return
    const layers = exportableLayers(doc.snapshot.nodes, o.visibleOnly)
    const out = new FolderWrites()
    const log = new ExportLog()
    let written = 0
    let skipped = 0
    for (const [i, layer] of layers.entries()) {
      store.set({ status: `Exporting layer ${i + 1} of ${layers.length}: ${layer.name}` })
      const asset = await doc.exportAsset(o.format, o.quality, { layer: layer.id, trim: o.trim, convert_srgb: false, embed_profile: o.embedProfile })
      if (asset.empty) {
        skipped += 1
        continue
      }
      try {
        const file = await out.file(dir, `${fileSafe(o.prefix, 'Layer')}_${String(i).padStart(4, '0')}_${fileSafe(layer.name, 'Layer')}.${EXTENSION[o.format]}`)
        if (file) {
          await saveAsset(file, asset)
          log.record(file.name, asset)
          written += 1
        }
      } finally {
        releaseAsset(asset)
      }
    }
    notify('info', `Exported ${written} layer${written === 1 ? '' : 's'} to ${dir.name}${skipped ? ` (${skipped} empty skipped)` : ''}${log.note()}${out.note()}`)
  }) as Promise<void>
}

export function exportPdf(quality: number, width: number, height: number): Promise<void> {
  return savePdfCopy(quality, { width, height })
}

export async function buildPdf(doc: DocumentSession, quality: number, size?: { readonly width: number; readonly height: number }): Promise<Uint8Array> {
  const jpeg = await exportBytes(doc, 'jpeg', quality, { convert_srgb: true, embed_profile: false, ...(size ? { width: size.width, height: size.height } : {}) })
  const probe = await exportBytes(doc, 'tiff', 100, { width: 1, height: 1, convert_srgb: true, embed_profile: true })
  return jpegPdf(jpeg, size?.width ?? doc.snapshot.width, size?.height ?? doc.snapshot.height, doc.snapshot.name, tiffIcc(probe))
}

function savePdfCopy(quality: number, size?: { readonly width: number; readonly height: number }): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const handle = await pickSaveHandle(`${doc.snapshot.name}${size ? '' : ' copy'}.pdf`, [PDF_TYPE])
    if (!handle) return
    store.set({ status: `Encoding ${handle.name}…` })
    const done = await writeBytesCopy(doc, handle, 'Photoshop PDF', [PDF_TYPE], () => buildPdf(doc, quality, size), pdfReport(bitDepth(doc.snapshot.color)))
    if (done) notify('info', `Saved a copy as ${done.handle.name} (${mib(done.asset.size)})`)
  }) as Promise<void>
}

export async function exportBytes(
  doc: DocumentSession,
  format: ExportFormat,
  quality: number,
  options: Parameters<DocumentSession['exportAsset']>[2] & { readonly colors?: number; readonly dither?: boolean },
): Promise<Uint8Array> {
  const asset = await doc.exportAsset(format, quality, options)
  try {
    return await readAsset(asset)
  } finally {
    releaseAsset(asset)
  }
}

export function saveBytes(name: string, format: ExportFormat, bytes: Uint8Array): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const handle = await pickSaveHandle(`${name}.${EXTENSION[format]}`, [EXPORT_TYPES[format]])
    if (!handle) return
    const done = await writeBytesCopy(doc, handle, formatLabel(format), [EXPORT_TYPES[format]], async () => bytes)
    if (done) notify('info', `Saved ${done.handle.name} (${(bytes.length / 1024).toFixed(1)} KB)`)
  }) as Promise<void>
}

import { jpegPdf, tiffIcc } from '../formats/pdf.ts'
import type { ProfilePolicy } from '../model/colorProfile.ts'
import { askProfilePolicy } from './profiles.ts'
import { downloadAsset, releaseAsset, uploadFile } from '../session/assets.ts'
import { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import { op } from '../model/ops.ts'
import type { CompatReport, ExportFormat, LayerNode } from '../model/types.ts'
import { guarded } from './internal.ts'
import { adopt } from './view.ts'
import { displayFactory } from '../session/displayFactory.ts'

const IMAGE_TYPES = [
  { description: 'Images (PSD, PNG, JPEG, GIF, BMP, TIFF, SVG)', accept: { 'image/vnd.adobe.photoshop': ['.psd', '.psb'], 'image/png': ['.png'], 'image/jpeg': ['.jpg', '.jpeg'], 'image/gif': ['.gif'], 'image/bmp': ['.bmp'], 'image/tiff': ['.tif', '.tiff'], 'image/svg+xml': ['.svg'] } },
]
const EXPORT_TYPES = {
  png: { description: 'PNG image', accept: { 'image/png': ['.png'] } },
  jpeg: { description: 'JPEG image', accept: { 'image/jpeg': ['.jpg'] } },
  gif: { description: 'GIF image', accept: { 'image/gif': ['.gif'] } },
  tiff: { description: 'TIFF image', accept: { 'image/tiff': ['.tif', '.tiff'] } },
  bmp: { description: 'BMP image', accept: { 'image/bmp': ['.bmp'] } },
  psd: { description: 'Photoshop document', accept: { 'image/vnd.adobe.photoshop': ['.psd'] } },
}
const EXTENSIONS: Record<ExportFormat, string> = { png: 'png', jpeg: 'jpg', gif: 'gif', tiff: 'tif', bmp: 'bmp', psd: 'psd' }

function showCompat(file: string, action: 'open' | 'save', report: CompatReport | null | undefined): void {
  if (report && (report.degraded.length > 0 || report.lost.length > 0)) store.set({ dialog: 'compat', compat: { file, action, report } })
}

const SVG_MAX_SIDE = 4096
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
    const fit = Math.min(1, SVG_MAX_SIDE / Math.max(nw, nh))
    const w = Math.max(1, Math.round(nw * fit))
    const h = Math.max(1, Math.round(nh * fit))
    svgNote = fit < 1 ? `${file.name} is ${Math.round(nw)} × ${Math.round(nh)}; rasterized at ${w} × ${h} (2D canvases above ${SVG_MAX_SIDE} px read back blank on this runtime)` : null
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

async function pickImage(): Promise<File | null> {
  const picker = (window as unknown as { showOpenFilePicker?: (o: unknown) => Promise<FileSystemFileHandle[]> }).showOpenFilePicker
  if (!picker) throw new Error('showOpenFilePicker is not available')
  try {
    const [handle] = await picker({ types: IMAGE_TYPES, multiple: false })
    if (!handle) return null
    const file = await handle.getFile()
    return /\.svg$/i.test(file.name) || file.type === 'image/svg+xml' ? await rasterizeSvg(file) : file
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
}

function baseName(name: string): string {
  return name.replace(/\.(png|jpe?g|gif|bmp|tiff?|psd|psb)$/i, '')
}

function mib(bytes: number): string {
  return `${(bytes / 2 ** 20).toFixed(bytes < 10 * 2 ** 20 ? 1 : 0)} MiB`
}

function progress(verb: string, name: string): (done: number, total: number) => void {
  return (done, total) => store.set({ status: `${verb} ${name}… ${Math.floor((done / Math.max(1, total)) * 100)}% of ${mib(total)}` })
}

export function openImage(): Promise<void> {
  return guarded(async () => {
    const file = await pickImage()
    if (!file) return
    store.set({ status: `Reading ${file.name}…` })
    const asset = await uploadFile(file, progress('Reading', file.name))
    try {
      const probe = await DocumentSession.probeProfile(asset)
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
      const { session, report, profile } = await DocumentSession.openAsset(displayFactory(), baseName(file.name), asset, policy)
      adopt(session)
      showSvgNote()
      if (profile?.action === 'ignored') store.set({ status: `Embedded profile ignored: ${profile.reason ?? 'unsupported'}` })
      showCompat(file.name, 'open', report)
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
      await doc.commit('Place Embedded', [op('image.place', '', { name: baseName(file.name), x: 0, y: 0, index, asset_id: asset.asset_id })])
      store.set({ status: '' })
      showSvgNote()
    } finally {
      releaseAsset(asset)
    }
  }) as Promise<void>
}

export function exportImage(format: ExportFormat): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${doc.snapshot.name}.${EXTENSIONS[format]}`, types: [EXPORT_TYPES[format]] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    store.set({ status: `Encoding ${handle.name}…` })
    const asset = await doc.exportAsset(format)
    try {
      const writable = await handle.createWritable()
      try {
        await downloadAsset(asset, (bytes) => writable.write(bytes as Uint8Array<ArrayBuffer>), progress('Writing', handle.name))
      } catch (error) {
        await writable.abort().catch(() => undefined)
        throw error
      }
      await writable.close()
      if (format === 'psd') doc.markSaved()
      store.set({ status: `${format === 'psd' ? 'Saved' : 'Exported'} ${handle.name} (${mib(asset.size)})` })
      showCompat(handle.name, 'save', asset.export_report)
    } finally {
      releaseAsset(asset)
    }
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
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${doc.snapshot.name}.${EXTENSIONS[o.format]}`, types: [EXPORT_TYPES[o.format]] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    store.set({ status: `Encoding ${handle.name}…` })
    const asset = await doc.exportAsset(o.format, o.quality, {
      width: o.width,
      height: o.height,
      convert_srgb: o.convertSrgb,
      embed_profile: o.embedProfile,
      ...((o.format === 'png' || o.format === 'gif') && !o.transparency ? { matte: [255, 255, 255] as const } : {}),
    })
    try {
      const writable = await handle.createWritable()
      try {
        await downloadAsset(asset, (bytes) => writable.write(bytes as Uint8Array<ArrayBuffer>), progress('Writing', handle.name))
      } catch (error) {
        await writable.abort().catch(() => undefined)
        throw error
      }
      await writable.close()
      store.set({ status: `Exported ${handle.name} (${o.width} × ${o.height}, ${mib(asset.size)})` })
    } finally {
      releaseAsset(asset)
    }
  }) as Promise<void>
}

export function saveCopy(format: ExportFormat | 'pdf', quality: number, embedProfile: boolean): Promise<void> {
  if (format === 'pdf') return savePdfCopy(quality)
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${doc.snapshot.name} copy.${EXTENSIONS[format]}`, types: [EXPORT_TYPES[format]] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    store.set({ status: `Encoding ${handle.name}…` })
    const asset = await doc.exportAsset(format, quality, format === 'psd' ? {} : { convert_srgb: false, embed_profile: embedProfile })
    try {
      const writable = await handle.createWritable()
      try {
        await downloadAsset(asset, (bytes) => writable.write(bytes as Uint8Array<ArrayBuffer>), progress('Writing', handle.name))
      } catch (error) {
        await writable.abort().catch(() => undefined)
        throw error
      }
      await writable.close()
      store.set({ status: `Saved a copy as ${handle.name} (${mib(asset.size)})` })
      showCompat(handle.name, 'save', asset.export_report)
    } finally {
      releaseAsset(asset)
    }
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

function fileSafe(name: string): string {
  return name.replace(/[\\/:*?"<>|\u0000-\u001f]+/g, '_').trim() || 'Layer'
}

export function exportLayersToFiles(o: LayerExportOptions): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const picker = (window as unknown as { showDirectoryPicker?: (o: unknown) => Promise<FileSystemDirectoryHandle> }).showDirectoryPicker
    if (!picker) throw new Error('showDirectoryPicker is not available')
    let dir: FileSystemDirectoryHandle
    try {
      dir = await picker({ mode: 'readwrite' })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    const layers = exportableLayers(doc.snapshot.nodes, o.visibleOnly)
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
        const name = `${fileSafe(o.prefix)}_${String(i).padStart(4, '0')}_${fileSafe(layer.name)}.${EXTENSIONS[o.format]}`
        const handle = await dir.getFileHandle(name, { create: true })
        const writable = await handle.createWritable()
        try {
          await downloadAsset(asset, (bytes) => writable.write(bytes as Uint8Array<ArrayBuffer>))
        } catch (error) {
          await writable.abort().catch(() => undefined)
          throw error
        }
        await writable.close()
        written += 1
      } finally {
        releaseAsset(asset)
      }
    }
    store.set({ status: `Exported ${written} layer${written === 1 ? '' : 's'} to ${dir.name}${skipped ? ` (${skipped} empty skipped)` : ''}` })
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
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${doc.snapshot.name}${size ? '' : ' copy'}.pdf`, types: [{ description: 'Photoshop PDF', accept: { 'application/pdf': ['.pdf'] } }] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    store.set({ status: `Encoding ${handle.name}…` })
    const pdf = await buildPdf(doc, quality, size)
    const writable = await handle.createWritable()
    await writable.write(pdf as Uint8Array<ArrayBuffer>)
    await writable.close()
    store.set({ status: `Saved a copy as ${handle.name} (${mib(pdf.length)})` })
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
    const parts: Uint8Array[] = []
    await downloadAsset(asset, async (bytes) => {
      parts.push(bytes.slice())
    })
    const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0))
    let at = 0
    for (const p of parts) {
      out.set(p, at)
      at += p.length
    }
    return out
  } finally {
    releaseAsset(asset)
  }
}

export function saveBytes(name: string, format: ExportFormat, bytes: Uint8Array): Promise<void> {
  return guarded(async () => {
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${name}.${EXTENSIONS[format]}`, types: [EXPORT_TYPES[format]] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    const writable = await handle.createWritable()
    await writable.write(bytes as Uint8Array<ArrayBuffer>)
    await writable.close()
    store.set({ status: `Saved ${handle.name} (${(bytes.length / 1024).toFixed(1)} KB)` })
  }) as Promise<void>
}

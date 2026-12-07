import { releaseAsset, saveAsset } from '../../session/assets.ts'
import { ExportLog, FolderWrites } from '../document/fileWrites.ts'
import type { DocumentSession } from '../../session/session.ts'
import { store } from '../../state/store.ts'
import type { ExportFormat, LayerNode } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { layersSvg, prepareSvgText, svgBounds } from './copyCss.ts'
import { pickFolder, writeBytes } from '../../platform/fileAccess.ts'
import { notify } from '../../state/notify.ts'

export interface AssetSpec {
  readonly file: string
  readonly format: ExportFormat | 'svg'
  readonly quality: number
  readonly scale?: number
  readonly width?: number
  readonly height?: number
}

const SPEC = /^(?:(\d+(?:\.\d+)?)%\s+|(\d+|\?)x(\d+|\?)\s+)?(.+?\.(png|jpe?g|gif|svg))(\d{1,3}%?)?$/i

export function parseAssetSpecs(name: string): AssetSpec[] {
  const out: AssetSpec[] = []
  for (const part of name.split(/[,+]/)) {
    const m = SPEC.exec(part.trim())
    if (!m) continue
    const ext = m[5]!.toLowerCase()
    const format: AssetSpec['format'] = ext === 'png' ? 'png' : ext === 'gif' ? 'gif' : ext === 'svg' ? 'svg' : 'jpeg'
    let quality = 90
    if (m[6] && format === 'jpeg') {
      const q = parseInt(m[6], 10)
      quality = m[6].endsWith('%') ? q : Math.min(100, q * 10)
    }
    const spec: AssetSpec = {
      file: m[4]!.replace(/[\\:*?"<>|\u0000-\u001f]+/g, '_').replace(/^\/+/, ''),
      format,
      quality: Math.max(1, Math.min(100, quality)),
      ...(m[1] ? { scale: parseFloat(m[1]) / 100 } : {}),
      ...(m[2] && m[2] !== '?' ? { width: parseInt(m[2], 10) } : {}),
      ...(m[3] && m[3] !== '?' ? { height: parseInt(m[3], 10) } : {}),
    }
    out.push(spec)
  }
  return out
}

export interface AssetVariant {
  readonly folder: string
  readonly scale: number
}

const DEFAULT = /^\s*default\s+/i

export function parseDefaults(nodes: readonly LayerNode[]): AssetVariant[] {
  const layer = nodes.find((n) => DEFAULT.test(n.name))
  if (!layer) return []
  const out: AssetVariant[] = []
  for (const part of layer.name.replace(DEFAULT, '').split(/[,+]/)) {
    const m = /^\s*(?:(\d+(?:\.\d+)?)(%|x)\s*)?([^\s]*\/)\s*$/i.exec(part)
    if (!m) continue
    const scale = m[1] ? (m[2] === '%' ? parseFloat(m[1]) / 100 : parseFloat(m[1])) : 1
    if (scale > 0 && scale <= 16) out.push({ folder: m[3]!, scale })
  }
  return out
}

export function assetLayers(nodes: readonly LayerNode[]): { node: LayerNode; specs: AssetSpec[] }[] {
  return nodes
    .filter((node) => !DEFAULT.test(node.name))
    .map((node) => ({ node, specs: parseAssetSpecs(node.name) }))
    .filter((a) => a.specs.length > 0)
}

async function folderFor(root: FileSystemDirectoryHandle, path: string): Promise<{ dir: FileSystemDirectoryHandle; name: string }> {
  const segments = path.split('/').filter((p) => p && p !== '.' && p !== '..')
  const name = segments.pop() ?? 'asset'
  let dir = root
  for (const seg of segments) dir = await dir.getDirectoryHandle(seg, { create: true })
  return { dir, name }
}

function variantSpec(base: AssetSpec, v: AssetVariant): AssetSpec {
  if (v.scale === 1) return { ...base, file: v.folder + base.file }
  const sized = base.width || base.height
  return {
    ...base,
    file: v.folder + base.file,
    ...(sized
      ? { ...(base.width ? { width: Math.max(1, Math.round(base.width * v.scale)) } : {}), ...(base.height ? { height: Math.max(1, Math.round(base.height * v.scale)) } : {}) }
      : { scale: (base.scale ?? 1) * v.scale }),
  }
}

async function writeOne(doc: DocumentSession, root: FileSystemDirectoryHandle, node: LayerNode, spec: AssetSpec, out: FolderWrites, log: ExportLog): Promise<boolean> {
  const target = await folderFor(root, spec.file)
  if (spec.format === 'svg') {
    await prepareSvgText([node])
    const svg = layersSvg([node], doc.snapshot.width, doc.snapshot.height, svgBounds(node))
    if (!svg) return false
    const file = await out.file(target.dir, target.name)
    if (!file) return false
    await writeBytes(file, svg)
    log.record(file.name, {})
    return true
  }
  const size = spec.width || spec.height ? { ...(spec.width ? { width: spec.width } : {}), ...(spec.height ? { height: spec.height } : {}) } : spec.scale ? { scale: spec.scale } : {}
  const asset = await doc.exportAsset(spec.format, spec.quality, { layer: node.id, trim: true, convert_srgb: true, embed_profile: false, ...size })
  if (asset.empty) return false
  try {
    const file = await out.file(target.dir, target.name)
    if (!file) return false
    await saveAsset(file, asset)
    log.record(file.name, asset)
    return true
  } finally {
    releaseAsset(asset)
  }
}

async function writeAll(doc: DocumentSession, dir: FileSystemDirectoryHandle): Promise<{ written: number; skipped: number; layers: number; note: string }> {
  const out = new FolderWrites()
  const log = new ExportLog()
  const found = assetLayers(doc.layers)
  const variants: AssetVariant[] = [{ folder: '', scale: 1 }, ...parseDefaults(doc.layers)]
  let written = 0
  let skipped = 0
  for (const { node, specs } of found) {
    for (const base of specs) {
      for (const v of variants) {
        if (await writeOne(doc, dir, node, variantSpec(base, v), out, log)) written += 1
        else skipped += 1
      }
    }
  }
  return { written, skipped, layers: found.length, note: `${log.note()}${out.note()}` }
}

export function generateImageAssets(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    if (assetLayers(doc.layers).length === 0) {
      store.set({ status: 'Image Assets: no layer is named like an asset (for example "logo.png" or "200% hero@2x.jpg80%").' })
      return
    }
    const dir = await pickFolder()
    if (!dir) return
    const t0 = performance.now()
    const r = await writeAll(doc, dir)
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    store.set({ status: `Image Assets: ${r.written} file${r.written === 1 ? '' : 's'} from ${r.layers} layer${r.layers === 1 ? '' : 's'} to ${dir.name} in ${seconds} s${r.skipped ? `, ${r.skipped} empty skipped` : ''}${r.note}` })
  }) as Promise<void>
}

interface Watch {
  readonly doc: DocumentSession
  readonly dir: FileSystemDirectoryHandle
  revision: number
  timer: ReturnType<typeof setInterval>
  busy: boolean
  runs: number
}

let watch: Watch | null = null

export function generatingFor(docId: string | null): boolean {
  return !!watch && watch.doc.id === docId
}

export function toggleGenerateAssets(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    if (watch) {
      clearInterval(watch.timer)
      const was = watch
      watch = null
      store.set({ status: `Image Assets: stopped generating for ${was.doc.snapshot.name} after ${was.runs} update${was.runs === 1 ? '' : 's'}` })
      if (was.doc.id === doc.id) return
    }
    const dir = await pickFolder()
    if (!dir) return
    const w: Watch = { doc, dir, revision: -1, busy: false, runs: 0, timer: setInterval(() => void tick(), 1000) }
    watch = w
    doc.own(() => {
      if (watch !== w) return
      clearInterval(w.timer)
      watch = null
    })
    const tick = async () => {
      if (watch !== w || w.busy || w.doc.closed) {
        if (w.doc.closed && watch === w) {
          clearInterval(w.timer)
          watch = null
        }
        return
      }
      const rev = w.doc.snapshot.revision
      if (rev === w.revision) return
      w.busy = true
      try {
        await w.doc.idle()
        const r = await writeAll(w.doc, w.dir)
        w.revision = rev
        w.runs += 1
        notify('info', `Image Assets: updated ${r.written} file${r.written === 1 ? '' : 's'} in ${w.dir.name} (revision ${rev})${r.note}`)
      } catch (error) {
        store.set({ status: `Image Assets: ${(error as Error).message}` })
      } finally {
        w.busy = false
      }
    }
    await tick()
  }) as Promise<void>
}

import { releaseAsset } from '../assets.ts'
import type { DocumentSession } from '../session.ts'
import { store } from '../store.ts'
import type { ExportFormat, LayerNode } from '../types.ts'
import { guarded } from './internal.ts'
import { layersSvg, svgBounds } from './copyCss.ts'
import { pickFolder, writeAsset } from './tempDoc.ts'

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
      file: m[4]!.replace(/[\\:*?"<>|\u0000-\u001f]+/g, '_'),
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

export function assetLayers(nodes: readonly LayerNode[]): { node: LayerNode; specs: AssetSpec[] }[] {
  return nodes.map((node) => ({ node, specs: parseAssetSpecs(node.name) })).filter((a) => a.specs.length > 0)
}

async function writeAll(doc: DocumentSession, dir: FileSystemDirectoryHandle): Promise<{ written: number; skipped: number; layers: number }> {
  const found = assetLayers(doc.layers)
  let written = 0
  let skipped = 0
  for (const { node, specs } of found) {
    for (const spec of specs) {
      if (spec.format === 'svg') {
        const svg = layersSvg([node], doc.snapshot.width, doc.snapshot.height, svgBounds(node))
        if (!svg) {
          skipped += 1
          continue
        }
        const handle = await dir.getFileHandle(spec.file, { create: true })
        const writable = await handle.createWritable()
        await writable.write(svg)
        await writable.close()
        written += 1
        continue
      }
      const size = spec.width || spec.height ? { ...(spec.width ? { width: spec.width } : {}), ...(spec.height ? { height: spec.height } : {}) } : spec.scale ? { scale: spec.scale } : {}
      const asset = await doc.exportAsset(spec.format, spec.quality, { layer: node.id, trim: true, convert_srgb: true, embed_profile: false, ...size })
      if (asset.empty) {
        skipped += 1
        continue
      }
      try {
        await writeAsset(dir, spec.file, asset)
        written += 1
      } finally {
        releaseAsset(asset)
      }
    }
  }
  return { written, skipped, layers: found.length }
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
    store.set({ status: `Image Assets: ${r.written} file${r.written === 1 ? '' : 's'} from ${r.layers} layer${r.layers === 1 ? '' : 's'} to ${dir.name} in ${seconds} s${r.skipped ? `, ${r.skipped} empty skipped` : ''}` })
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
        store.set({ status: `Image Assets: updated ${r.written} file${r.written === 1 ? '' : 's'} in ${w.dir.name} (revision ${rev})` })
      } catch (error) {
        store.set({ status: `Image Assets: ${(error as Error).message}` })
      } finally {
        w.busy = false
      }
    }
    await tick()
  }) as Promise<void>
}

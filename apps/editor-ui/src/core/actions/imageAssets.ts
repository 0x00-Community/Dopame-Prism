import { releaseAsset } from '../assets.ts'
import { store } from '../store.ts'
import type { ExportFormat, LayerNode } from '../types.ts'
import { guarded } from './internal.ts'
import { pickFolder, writeAsset } from './tempDoc.ts'

export interface AssetSpec {
  readonly file: string
  readonly format: ExportFormat
  readonly quality: number
  readonly scale?: number
  readonly width?: number
  readonly height?: number
}

const SPEC = /^(?:(\d+(?:\.\d+)?)%\s+|(\d+|\?)x(\d+|\?)\s+)?(.+?\.(png|jpe?g|gif))(\d{1,3}%?)?$/i

export function parseAssetSpecs(name: string): AssetSpec[] {
  const out: AssetSpec[] = []
  for (const part of name.split(/[,+]/)) {
    const m = SPEC.exec(part.trim())
    if (!m) continue
    const ext = m[5]!.toLowerCase()
    const format: ExportFormat = ext === 'png' ? 'png' : ext === 'gif' ? 'gif' : 'jpeg'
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

export function generateImageAssets(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const found = assetLayers(doc.layers)
    if (found.length === 0) {
      store.set({ status: 'Image Assets: no layer is named like an asset (for example "logo.png" or "200% hero@2x.jpg80%").' })
      return
    }
    const dir = await pickFolder()
    if (!dir) return
    const t0 = performance.now()
    let written = 0
    let skipped = 0
    for (const { node, specs } of found) {
      for (const spec of specs) {
        store.set({ status: `Image Assets: ${spec.file}` })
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
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    store.set({ status: `Image Assets: ${written} file${written === 1 ? '' : 's'} from ${found.length} layer${found.length === 1 ? '' : 's'} to ${dir.name} in ${seconds} s${skipped ? `, ${skipped} empty skipped` : ''}` })
  }) as Promise<void>
}

import { downloadAsset, releaseAsset } from '../assets.ts'
import { store } from '../store.ts'
import type { LayerNode } from '../types.ts'
import { layerId, vectorElement } from './copyCss.ts'
import { guarded } from './internal.ts'

function plain(n: LayerNode): boolean {
  const effects = n.style && !n.effects_hidden && Object.values(n.style).some((e) => typeof e === 'object' && e !== null && (e as { enabled?: boolean }).enabled)
  return !effects && !n.mask && n.blend_mode === 'normal' && (n.fill ?? 1) === 1
}

function base64(bytes: Uint8Array): string {
  let s = ''
  for (let i = 0; i < bytes.length; i += 32768) s += String.fromCharCode(...bytes.subarray(i, i + 32768))
  return btoa(s)
}

export function exportSvg(size?: { readonly width: number; readonly height: number }): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${doc.snapshot.name}.svg`, types: [{ description: 'SVG image', accept: { 'image/svg+xml': ['.svg'] } }] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    const t0 = performance.now()
    const { width, height } = doc.snapshot
    const top = doc.layers.filter((n) => n.parent_id === null && n.visible)
    const skipped = top.filter((n) => n.kind === 'adjustment').length
    const parts: string[] = []
    let vectors = 0
    let images = 0
    for (const n of top) {
      if (n.kind === 'adjustment') continue
      const vector = plain(n) ? vectorElement(n, width, height) : null
      if (vector) {
        parts.push(`  <g id="${layerId(n.name)}">${vector}</g>`)
        vectors += 1
        continue
      }
      const asset = await doc.exportAsset('png', 100, { layer: n.id, trim: true, convert_srgb: true, embed_profile: false })
      if (asset.empty) continue
      try {
        const chunks: Uint8Array[] = []
        await downloadAsset(asset, async (b) => {
          chunks.push(b.slice())
        })
        const bytes = new Uint8Array(chunks.reduce((k, c) => k + c.length, 0))
        let at = 0
        for (const c of chunks) {
          bytes.set(c, at)
          at += c.length
        }
        const blend = n.blend_mode === 'normal' || n.blend_mode === 'pass-through' ? '' : ` style="mix-blend-mode:${n.blend_mode === 'linear-dodge' ? 'plus-lighter' : n.blend_mode}"`
        parts.push(`  <image id="${layerId(n.name)}" x="${asset.x ?? 0}" y="${asset.y ?? 0}" width="${asset.width}" height="${asset.height}"${blend} href="data:image/png;base64,${base64(bytes)}"/>`)
        images += 1
      } finally {
        releaseAsset(asset)
      }
    }
    const svg = `<svg xmlns="http://www.w3.org/2000/svg" width="${size?.width ?? width}" height="${size?.height ?? height}" viewBox="0 0 ${width} ${height}">\n${parts.join('\n')}\n</svg>\n`
    const writable = await handle.createWritable()
    await writable.write(svg)
    await writable.close()
    const ms = Math.round(performance.now() - t0)
    store.set({ status: `Exported ${handle.name}: ${vectors} vector layer${vectors === 1 ? '' : 's'}, ${images} image${images === 1 ? '' : 's'}${skipped ? `, ${skipped} adjustment layer${skipped === 1 ? '' : 's'} not exported` : ''} (${Math.round(svg.length / 1024)} KB, ${ms} ms)` })
  }) as Promise<void>
}

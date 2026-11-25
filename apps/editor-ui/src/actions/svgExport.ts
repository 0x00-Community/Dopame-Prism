import { downloadAsset, releaseAsset } from '../session/assets.ts'
import type { DocumentSession } from '../session/session.ts'
import { store } from '../state/store.ts'
import type { LayerNode } from '../model/types.ts'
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

export async function buildSvg(doc: DocumentSession, size?: { readonly width: number; readonly height: number }): Promise<{ svg: string; vectors: number; images: number; groups: number; skipped: number }> {
  const { width, height } = doc.snapshot
  const children = (parent: string | null) => doc.layers.filter((n) => n.parent_id === parent && n.visible)
  const hasAdjustment = (id: string): boolean => doc.layers.some((n) => n.parent_id === id && (n.kind === 'adjustment' || (n.kind === 'group' && hasAdjustment(n.id))))
  const top = children(null)
  const skipped = top.filter((n) => n.kind === 'adjustment').length
  let vectors = 0
  let images = 0
  let groups = 0
  const image = async (n: LayerNode, pad: string): Promise<string | null> => {
    const asset = await doc.exportAsset('png', 100, { layer: n.id, trim: true, convert_srgb: true, embed_profile: false })
    if (asset.empty) return null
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
      images += 1
      return `${pad}<image id="${layerId(n.name)}" x="${asset.x ?? 0}" y="${asset.y ?? 0}" width="${asset.width}" height="${asset.height}"${blend} href="data:image/png;base64,${base64(bytes)}"/>`
    } finally {
      releaseAsset(asset)
    }
  }
  const emit = async (nodes: readonly LayerNode[], pad: string): Promise<string[]> => {
    const out: string[] = []
    for (const n of nodes) {
      if (n.kind === 'adjustment') continue
      if (n.kind === 'group' && plain({ ...n, blend_mode: n.blend_mode === 'pass-through' ? 'normal' : n.blend_mode }) && n.opacity === 1 && !hasAdjustment(n.id)) {
        const inner = await emit(children(n.id), pad + '  ')
        out.push(`${pad}<g id="${layerId(n.name)}">`, ...inner, `${pad}</g>`)
        groups += 1
        continue
      }
      const vector = n.kind !== 'group' && plain(n) ? vectorElement(n, width, height) : null
      if (vector) {
        out.push(`${pad}<g id="${layerId(n.name)}">${vector}</g>`)
        vectors += 1
        continue
      }
      const img = await image(n, pad)
      if (img) out.push(img)
    }
    return out
  }
  const parts = await emit(top, '  ')
  const svg = `<svg xmlns="http://www.w3.org/2000/svg" width="${size?.width ?? width}" height="${size?.height ?? height}" viewBox="0 0 ${width} ${height}">\n${parts.join('\n')}\n</svg>\n`
  return { svg, vectors, images, groups, skipped }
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
    const { svg, vectors, images, groups, skipped } = await buildSvg(doc, size)
    const writable = await handle.createWritable()
    await writable.write(svg)
    await writable.close()
    const ms = Math.round(performance.now() - t0)
    store.set({ status: `Exported ${handle.name}: ${vectors} vector layer${vectors === 1 ? '' : 's'}, ${images} image${images === 1 ? '' : 's'}, ${groups} group${groups === 1 ? '' : 's'}${skipped ? `, ${skipped} adjustment layer${skipped === 1 ? '' : 's'} not exported` : ''} (${Math.round(svg.length / 1024)} KB, ${ms} ms)` })
  }) as Promise<void>
}

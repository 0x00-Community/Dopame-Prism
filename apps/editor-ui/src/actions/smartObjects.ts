import { invert3, apply3, type Homography } from '../model/geometry/projective.ts'
import { op } from '../model/ops.ts'
import { store } from '../state/store.ts'
import { guarded } from './internal.ts'

const IMAGE_TYPES = [{ description: 'Images', accept: { 'image/png': ['.png'], 'image/jpeg': ['.jpg', '.jpeg'] } }]

function activeSmart() {
  const doc = store.doc
  const layer = doc?.activeLayer
  return doc && layer?.kind === 'smart' && layer.smart ? { doc, layer, smart: layer.smart } : null
}

export function newSmartObjectViaCopy(): void {
  const s = activeSmart()
  if (!s) return
  void guarded(() => s.doc.commit('New Smart Object via Copy', [op('layer.duplicate', s.layer.id, { name: `${s.layer.name} copy` })]))
}

export function resetSmartTransform(): void {
  const s = activeSmart()
  if (!s) return
  const m = s.smart.matrix as unknown as Homography
  const inv = invert3(m)
  if (!inv) return
  const [cx, cy] = apply3(m, s.smart.w / 2, s.smart.h / 2)
  const tx = cx - s.smart.w / 2
  const ty = cy - s.smart.h / 2
  const reset = [inv[0] + tx * inv[6], inv[1] + tx * inv[7], inv[2] + tx * inv[8], inv[3] + ty * inv[6], inv[4] + ty * inv[7], inv[5] + ty * inv[8], inv[6], inv[7], inv[8]]
  void guarded(() => s.doc.commit('Reset Transform', [op('layer.transform', s.layer.id, { matrix: reset, resample: 'bicubic' })]))
}

async function decode(file: File): Promise<{ w: number; h: number; rgba: Uint8Array }> {
  const bitmap = await createImageBitmap(file, { premultiplyAlpha: 'none', colorSpaceConversion: 'none' })
  const canvas = document.createElement('canvas')
  canvas.width = bitmap.width
  canvas.height = bitmap.height
  const ctx = canvas.getContext('2d', { willReadFrequently: true })!
  ctx.drawImage(bitmap, 0, 0)
  const data = ctx.getImageData(0, 0, bitmap.width, bitmap.height).data
  return { w: bitmap.width, h: bitmap.height, rgba: new Uint8Array(data.buffer, data.byteOffset, data.byteLength) }
}

export function replaceSmartContents(): Promise<void> {
  const s = activeSmart()
  if (!s) return Promise.resolve()
  return guarded(async () => {
    const picker = (window as unknown as { showOpenFilePicker?: (o: unknown) => Promise<FileSystemFileHandle[]> }).showOpenFilePicker
    if (!picker) throw new Error('showOpenFilePicker is not available')
    let file: File
    try {
      const [handle] = await picker({ types: IMAGE_TYPES, multiple: false })
      if (!handle) return
      file = await handle.getFile()
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    const { w, h, rgba } = await decode(file)
    const m = s.smart.matrix as unknown as Homography
    const [ox, oy] = apply3(m, s.smart.w / 2, s.smart.h / 2)
    const [nx, ny] = apply3(m, w / 2, h / 2)
    const recentre = Math.abs(ox - nx) > 1e-6 || Math.abs(oy - ny) > 1e-6
    await s.doc.commit(
      'Replace Contents',
      [
        op('layer.smart.replace', s.layer.id, { w, h, binary_index: 0 }),
        ...(recentre ? [op('layer.transform', s.layer.id, { matrix: [1, 0, ox - nx, 0, 1, oy - ny, 0, 0, 1], resample: 'bicubic' })] : []),
      ],
      { bin: rgba },
    )
    store.set({ status: `Replaced the contents of ${s.layer.name} with ${file.name} (${w} × ${h})` })
  }) as Promise<void>
}

export function exportSmartContents(): Promise<void> {
  const s = activeSmart()
  if (!s) return Promise.resolve()
  return guarded(async () => {
    const picker = (window as unknown as { showSaveFilePicker?: (o: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker
    if (!picker) throw new Error('showSaveFilePicker is not available')
    let handle: FileSystemFileHandle
    try {
      handle = await picker({ suggestedName: `${s.layer.name}.png`, types: [IMAGE_TYPES[0]] })
    } catch (error) {
      if ((error as DOMException).name === 'AbortError') return
      throw error
    }
    const { rect, bin } = await s.doc.readSmartSource(s.layer.id)
    const canvas = document.createElement('canvas')
    canvas.width = rect.w
    canvas.height = rect.h
    canvas.getContext('2d')!.putImageData(new ImageData(Uint8ClampedArray.from(bin), rect.w, rect.h), 0, 0)
    const blob = await new Promise<Blob>((resolve, reject) => canvas.toBlob((b) => (b ? resolve(b) : reject(new Error('PNG encoding failed'))), 'image/png'))
    const writable = await handle.createWritable()
    await writable.write(blob)
    await writable.close()
    store.set({ status: `Exported ${handle.name} (${rect.w} × ${rect.h})` })
  }) as Promise<void>
}

import { op, type EditOp } from '../../model/ops.ts'
import { call } from '../../platform/rpc.ts'
import { store } from '../../state/store.ts'
import type { Rect } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { TempDoc } from '../../session/tempDoc.ts'
import { pickSaveHandle } from '../../platform/fileAccess.ts'
import { writeBytesCopy } from '../document/fileWrites.ts'
import { notify } from '../../state/notify.ts'

export function latticeImage(n: number): Uint8Array {
  const w = n * n
  const out = new Uint8Array(w * n * 4)
  for (let g = 0; g < n; g++) {
    for (let b = 0; b < n; b++) {
      for (let r = 0; r < n; r++) {
        const i = (g * w + b * n + r) * 4
        out[i] = Math.round((r * 255) / (n - 1))
        out[i + 1] = Math.round((g * 255) / (n - 1))
        out[i + 2] = Math.round((b * 255) / (n - 1))
        out[i + 3] = 255
      }
    }
  }
  return out
}

export function cubeText(title: string, n: number, rgba: Uint8Array): string {
  const w = n * n
  const lines = [`TITLE "${title.replace(/"/g, "'")}"`, `LUT_3D_SIZE ${n}`, 'DOMAIN_MIN 0.0 0.0 0.0', 'DOMAIN_MAX 1.0 1.0 1.0']
  for (let b = 0; b < n; b++) {
    for (let g = 0; g < n; g++) {
      for (let r = 0; r < n; r++) {
        const i = (g * w + b * n + r) * 4
        lines.push(`${(rgba[i]! / 255).toFixed(6)} ${(rgba[i + 1]! / 255).toFixed(6)} ${(rgba[i + 2]! / 255).toFixed(6)}`)
      }
    }
  }
  return lines.join('\n') + '\n'
}

const CUBE_TYPE = { description: 'Cube LUT', accept: { 'text/plain': ['.cube'] } }

export function exportColorLookup(): Promise<void> {
  return guarded(async () => {
    const doc = store.doc
    if (!doc) return
    if (!doc.layers.some((l) => l.kind === 'adjustment' && l.visible)) {
      notify('refusal', 'Color Lookup Tables: the document has no visible adjustment layers to export.')
      return
    }
    const n = doc.snapshot.width >= 33 * 33 && doc.snapshot.height >= 33 ? 33 : doc.snapshot.width >= 17 * 17 && doc.snapshot.height >= 17 ? 17 : 0
    if (n === 0) {
      notify('refusal', 'Color Lookup Tables: the canvas must be at least 289 × 17 pixels.')
      return
    }
    const handle = await pickSaveHandle(`${doc.snapshot.name}.cube`, [CUBE_TYPE])
    if (!handle) return
    const t0 = performance.now()
    const rgba = await TempDoc.use(TempDoc.duplicate(doc), async (temp) => {
      const hide: EditOp[] = temp.snapshot.nodes.filter((l) => l.kind !== 'adjustment' && l.kind !== 'group' && l.visible).map((l) => op('layer.visibility.set', l.id, { visible: false }))
      if (hide.length > 0) await temp.commit('Hide Pixels', hide)
      const rect: Rect = { x: 0, y: 0, w: n * n, h: n }
      await temp.commit('Lattice', [op('pixels.paste', '', { rect, name: 'Lattice', index: 0 })], latticeImage(n))
      const reply = await call<{ rect: Rect }>('composite.read', { document_id: temp.id, rect, level: 0 })
      return reply.bin ?? new Uint8Array()
    })
    const done = await writeBytesCopy(doc, handle, 'Cube LUT', [CUBE_TYPE], async () => cubeText(doc.snapshot.name, n, rgba))
    if (done) notify('info', `Exported ${done.handle.name}: ${n}³ grid from the adjustment layers in ${Math.round(performance.now() - t0)} ms`)
  }) as Promise<void>
}

import { op, type EditOp } from '../../model/ops.ts'
import { store } from '../../state/store.ts'
import type { LayerNode, Rect } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { buildStack } from './loadStack.ts'
import { pickImages } from '../../platform/fileAccess.ts'
import { fit } from '../core/view.ts'
import { notify } from '../../state/notify.ts'
import { refuseInWorkspace } from '../core/modal.ts'

const SEAM = 200

function intersect(a: Rect, b: Rect): Rect | null {
  const x = Math.max(a.x, b.x)
  const y = Math.max(a.y, b.y)
  const r = Math.min(a.x + a.w, b.x + b.w)
  const bt = Math.min(a.y + a.h, b.y + b.h)
  return r > x && bt > y ? { x, y, w: r - x, h: bt - y } : null
}

export function seamGradient(below: Rect, above: Rect): { x0: number; y0: number; x1: number; y1: number } | null {
  const o = intersect(below, above)
  if (!o) return null
  const dx = above.x + above.w / 2 - (below.x + below.w / 2)
  const dy = above.y + above.h / 2 - (below.y + below.h / 2)
  if (Math.abs(dx) >= Math.abs(dy)) {
    const mid = o.x + o.w / 2
    const half = Math.min(o.w, SEAM) / 2
    const y = o.y + o.h / 2
    return dx >= 0 ? { x0: mid - half, y0: y, x1: mid + half, y1: y } : { x0: mid + half, y0: y, x1: mid - half, y1: y }
  }
  const mid = o.y + o.h / 2
  const half = Math.min(o.h, SEAM) / 2
  const x = o.x + o.w / 2
  return dy >= 0 ? { x0: x, y0: mid - half, x1: x, y1: mid + half } : { x0: x, y0: mid + half, x1: x, y1: mid - half }
}

export function panoramaSeamOps(layers: readonly LayerNode[]): EditOp[] {
  const ops: EditOp[] = []
  for (let i = 1; i < layers.length; i++) {
    const g = seamGradient(layers[i - 1]!.bounds, layers[i]!.bounds)
    if (!g) continue
    const id = layers[i]!.id
    ops.push(op('mask.add', id, { from: 'reveal_all' }))
    ops.push(op('gradient.apply', id, { kind: 'linear', ...g, from: [0, 0, 0, 255], to: [255, 255, 255, 255], opacity: 1, dither: false, channel: 'mask' }))
  }
  return ops
}

export function photomerge(blend: boolean): Promise<void> {
  if (refuseInWorkspace('run Photomerge')) return Promise.resolve()
  return guarded(async () => {
    const files = await pickImages()
    if (!files || files.length < 2) {
      if (files && files.length === 1) notify('refusal', 'Photomerge needs at least two images.')
      return
    }
    const t0 = performance.now()
    const doc = await buildStack(files, 'Untitled_Panorama', 'chain')
    store.set({ status: 'Photomerge: revealing the whole panorama…' })
    await doc.commit('Reveal All', [op('canvas.reveal_all', '', {})])
    let seams = 0
    if (blend) {
      const ops = panoramaSeamOps(doc.layers)
      seams = ops.length / 2
      if (ops.length > 0) await doc.commit('Blend Images Together', ops)
    }
    fit(doc)
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    notify('info', `Photomerge: ${files.length} images into ${doc.snapshot.width} × ${doc.snapshot.height}${blend ? `, ${seams} blended seam${seams === 1 ? '' : 's'}` : ''} in ${seconds} s`)
  }) as Promise<void>
}

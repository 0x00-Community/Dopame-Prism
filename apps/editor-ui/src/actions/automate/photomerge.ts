import { op, type EditOp, type PanoLayout } from '../../model/ops.ts'
import { store } from '../../state/store.ts'
import type { LayerNode, Rect } from '../../model/types.ts'
import { guarded } from '../core/internal.ts'
import { buildStack, type StackSource } from './loadStack.ts'
import type { DocumentSession } from '../../session/session.ts'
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

export interface PhotomergeOptions {
  readonly layout: PanoLayout
  readonly sources: readonly StackSource[]
  readonly blend: boolean
  readonly vignette: boolean
  readonly distortion: boolean
  readonly fill: boolean
}

function watchProgress(doc: DocumentSession, verb: string): () => void {
  let stopped = false
  const tick = async () => {
    while (!stopped) {
      await new Promise((r) => setTimeout(r, 250))
      if (stopped) return
      const p = await doc.jobProgress().catch(() => null)
      if (!stopped && p) store.set({ status: `${verb}: ${p.stage || 'working'}${p.progress ? ` ${Math.round(p.progress * 100)} %` : ''} (Esc cancels)` })
    }
  }
  void tick()
  return () => {
    stopped = true
  }
}

async function fillTransparent(doc: DocumentSession): Promise<void> {
  const top = doc.layers[doc.layers.length - 1]
  if (!top) return
  store.set({ status: 'Photomerge: stamping the panorama…' })
  const receipt = await doc.commit('Content-Aware Fill', [op('layer.stamp', top.id, { name: 'Panorama' })])
  const stamped = receipt?.affected.created[0]
  if (!stamped) return
  const stop = watchProgress(doc, 'Photomerge: filling transparent areas')
  try {
    await doc.commit(
      'Content-Aware Fill',
      [
        op('selection.from_alpha', stamped, { mode: 'replace' }),
        op('selection.invert', '', {}),
        op('selection.modify', '', { kind: 'expand', radius: 2 }),
        op('fill.content_aware', stamped, { seed: 1 }),
        op('selection.clear', '', {}),
      ],
      { amend: true, cancellable: true },
    )
  } finally {
    stop()
  }
}

export function photomerge(o: PhotomergeOptions): Promise<void> {
  if (refuseInWorkspace('run Photomerge')) return Promise.resolve()
  return guarded(async () => {
    if (o.sources.length < 2) {
      notify('refusal', 'Photomerge needs at least two images.')
      return
    }
    const t0 = performance.now()
    const doc = await buildStack(o.sources, 'Untitled_Panorama', false, 'Photomerge')
    const ids = doc.layers.map((n) => n.id)
    const stop = watchProgress(doc, 'Photomerge')
    try {
      await doc.commit('Photomerge', [op('layers.photomerge', '', { ids, layout: o.layout, blend: o.blend, vignette: o.vignette, distortion: o.distortion })], { cancellable: true })
    } finally {
      stop()
    }
    if (o.fill) await fillTransparent(doc)
    fit(doc)
    const placed = doc.layers.filter((n) => ids.includes(n.id) && n.visible).length
    const seconds = ((performance.now() - t0) / 1000).toFixed(1)
    notify('info', `Photomerge: ${placed} of ${o.sources.length} images into ${doc.snapshot.width} × ${doc.snapshot.height} in ${seconds} s${placed < o.sources.length ? '; the hidden layers did not overlap the others' : ''}`)
  }) as Promise<void>
}

import { store } from '../../state/store.ts'
import { op } from '../../model/ops.ts'
import { rectQuad8, warped, warpField, type Quad8, type WarpPlane } from '../../model/geometry/perspectiveWarp.ts'
import { guardLayer } from '../core/guard.ts'
import { guarded } from '../core/internal.ts'
import { viewport } from '../../platform/viewport.ts'
import { hint, notify } from '../../state/notify.ts'

const SNAP = 12

function preview(): void {
  const doc = store.doc
  const p = store.state.perspWarp
  if (!doc || !p) return
  const field = p.mode === 'warp' && warped(p.planes) ? warpField(p.planes, doc.snapshot.width, doc.snapshot.height) : null
  if (field) doc.display.setFilter(p.layerId, { kind: 'field', radius: 1, field, canvas: { w: doc.snapshot.width, h: doc.snapshot.height } })
  else doc.display.setFilter(null, null)
  viewport.invalidate()
}

export function beginPerspectiveWarp(): void {
  const doc = store.doc
  if (!doc) return
  if (doc.selection) {
    notify('refusal', 'Perspective Warp works on whole layers; deselect first.')
    return
  }
  const layer = guardLayer(doc, {
    group: 'use Perspective Warp',
    hidden: 'use Perspective Warp',
    text: 'using Perspective Warp',
    mask: 'Perspective Warp on layer masks is not supported yet.',
    locks: { verb: 'use Perspective Warp', refuse: ['pixels', 'position'] },
  })
  if (!layer) return
  store.set({ perspWarp: { layerId: layer.id, mode: 'layout', planes: [] }, menu: null })
  hint('Draw a plane, then switch to Warp and drag its corners.')
  viewport.invalidate()
}

export function setPerspectiveWarpMode(mode: 'layout' | 'warp'): void {
  const p = store.state.perspWarp
  if (!p || p.mode === mode) return
  store.set({ perspWarp: { ...p, mode } })
  preview()
}

function snapPoint(planes: readonly WarpPlane[], x: number, y: number, zoom: number): [number, number] {
  let best: [number, number] = [x, y]
  let near = SNAP / zoom
  for (const p of planes) {
    for (let k = 0; k < 8; k += 2) {
      const d = Math.hypot(p.src[k]! - x, p.src[k + 1]! - y)
      if (d < near) {
        near = d
        best = [p.src[k]!, p.src[k + 1]!]
      }
    }
  }
  return best
}

export function addPerspectivePlane(x: number, y: number, w: number, h: number): void {
  const p = store.state.perspWarp
  const zoom = store.doc?.view.zoom ?? 1
  if (!p || w < 4 || h < 4) return
  const corners = rectQuad8(x, y, w, h)
  const snapped: number[] = []
  for (let k = 0; k < 8; k += 2) snapped.push(...snapPoint(p.planes, corners[k]!, corners[k + 1]!, zoom))
  const quad = snapped as unknown as Quad8
  store.set({ perspWarp: { ...p, planes: [...p.planes, { src: quad, dst: quad }] } })
  viewport.invalidate()
}

export function perspectiveVertexAt(x: number, y: number, zoom: number): { plane: number; corner: number } | null {
  const p = store.state.perspWarp
  if (!p) return null
  for (let i = p.planes.length - 1; i >= 0; i--) {
    const q = p.mode === 'warp' ? p.planes[i]!.dst : p.planes[i]!.src
    for (let c = 0; c < 4; c++) if (Math.hypot((q[2 * c]! - x) * zoom, (q[2 * c + 1]! - y) * zoom) <= 8) return { plane: i, corner: c }
  }
  return null
}

export function movePerspectiveVertex(plane: number, corner: number, x: number, y: number, live = true): void {
  const p = store.state.perspWarp
  const at = p?.planes[plane]
  if (!p || !at) return
  const sx = at.src[2 * corner]!
  const sy = at.src[2 * corner + 1]!
  const layout = p.mode === 'layout'
  const planes = p.planes.map((pl): WarpPlane => {
    const src = [...pl.src]
    const dst = [...pl.dst]
    for (let c = 0; c < 4; c++) {
      if (Math.abs(pl.src[2 * c]! - sx) > 0.5 || Math.abs(pl.src[2 * c + 1]! - sy) > 0.5) continue
      if (layout) {
        dst[2 * c] = dst[2 * c]! + x - src[2 * c]!
        dst[2 * c + 1] = dst[2 * c + 1]! + y - src[2 * c + 1]!
        src[2 * c] = x
        src[2 * c + 1] = y
      } else {
        dst[2 * c] = x
        dst[2 * c + 1] = y
      }
    }
    return { src: src as unknown as Quad8, dst: dst as unknown as Quad8 }
  })
  store.set({ perspWarp: { ...p, planes } })
  if (live) preview()
  else viewport.invalidate()
}

export function cancelPerspectiveWarp(): void {
  store.doc?.display.setFilter(null, null)
  store.set({ perspWarp: null, status: '' })
  viewport.invalidate()
}

export function commitPerspectiveWarp(): void {
  const doc = store.doc
  const p = store.state.perspWarp
  if (!doc || !p) return
  store.set({ perspWarp: null, status: '' })
  const clear = () => {
    doc.display.setFilter(null, null)
    viewport.invalidate()
  }
  if (!warped(p.planes)) return clear()
  const planes = p.planes.map((pl) => ({ src: [...pl.src], dst: [...pl.dst] }))
  void guarded(() => doc.commit('Perspective Warp', [op('layer.perspective_warp', p.layerId, { planes })], { onApply: clear })).finally(clear)
}

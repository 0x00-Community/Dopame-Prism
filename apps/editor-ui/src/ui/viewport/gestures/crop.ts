import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { cropHandleAt } from '../../overlays/crop.tsx'
import { toDoc, type Gesture } from '../input.ts'
import { insideQuad, moveQuad, rectQuad, type Quad } from '../../../model/geometry/projective.ts'
import type { GestureContext } from './context.ts'

export function crop(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const W = d.snapshot.width
  const H = d.snapshot.height
  const box = store.state.crop ?? { x: 0, y: 0, w: W, h: H }
  const handle = cropHandleAt(box, start.x, start.y, 10 / d.view.zoom)
  const ratio = (() => {
    const r = store.state.cropRatio
    if (r === 'free') return 0
    if (r === 'original') return W / H
    const [a, b] = r.split(':').map(Number)
    return a && b ? a / b : 0
  })()
  const fitRatio = (x0: number, y0: number, x1: number, y1: number): [number, number] => {
    if (!ratio) return [x1, y1]
    let w = x1 - x0
    let h = y1 - y0
    if (Math.abs(w) / Math.max(1e-6, Math.abs(h)) > ratio) h = Math.sign(h || 1) * Math.abs(w) / ratio
    else w = Math.sign(w || 1) * Math.abs(h) * ratio
    return [x0 + w, y0 + h]
  }
  const clampBox = (x0: number, y0: number, x1: number, y1: number) => {
    const ax = Math.max(0, Math.min(W, Math.round(Math.min(x0, x1))))
    const ay = Math.max(0, Math.min(H, Math.round(Math.min(y0, y1))))
    const bx = Math.max(0, Math.min(W, Math.round(Math.max(x0, x1))))
    const by = Math.max(0, Math.min(H, Math.round(Math.max(y0, y1))))
    return { x: ax, y: ay, w: bx - ax, h: by - ay }
  }
  const inBox = start.x >= box.x && start.x <= box.x + box.w && start.y >= box.y && start.y <= box.y + box.h
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      if (handle && ratio) {
        const ax = handle[0] < 0 ? box.x + box.w : box.x
        const ay = handle[1] < 0 ? box.y + box.h : box.y
        const px = handle[0] === 0 ? ax + (p.y - ay) * ratio * (handle[1] < 0 ? -1 : 1) : p.x
        const py = handle[1] === 0 ? ay + (p.x - ax) / ratio * (handle[0] < 0 ? -1 : 1) : p.y
        const [bx, by] = fitRatio(ax, ay, px, py)
        actions.setCrop(clampBox(ax, ay, bx, by))
      } else if (handle) {
        const x0 = handle[0] < 0 ? p.x : box.x
        const x1 = handle[0] > 0 ? p.x : box.x + box.w
        const y0 = handle[1] < 0 ? p.y : box.y
        const y1 = handle[1] > 0 ? p.y : box.y + box.h
        actions.setCrop(clampBox(x0, y0, x1, y1))
      } else if (inBox) {
        const dx = Math.max(-box.x, Math.min(W - box.x - box.w, Math.round(p.x - start.x)))
        const dy = Math.max(-box.y, Math.min(H - box.y - box.h, Math.round(p.y - start.y)))
        actions.setCrop({ ...box, x: box.x + dx, y: box.y + dy })
      } else {
        const [bx, by] = fitRatio(start.x, start.y, p.x, p.y)
        actions.setCrop(clampBox(start.x, start.y, bx, by))
      }
    },
    up: () => undefined,
  }
}

export function perspectiveCrop(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const quad = store.state.perspCrop
  const reach = 10 / d.view.zoom
  const corner = quad ? quad.findIndex((p) => Math.hypot(p[0] - start.x, p[1] - start.y) <= reach) : -1
  const inside = !!quad && corner < 0 && insideQuad(quad, start.x, start.y)
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      if (quad && corner >= 0) {
        const next = quad.map((q, i) => (i === corner ? ([p.x, p.y] as const) : q)) as unknown as Quad
        actions.setPerspectiveCrop(next)
        return
      }
      if (quad && inside) {
        actions.setPerspectiveCrop(moveQuad(quad, p.x - start.x, p.y - start.y))
        return
      }
      const x = Math.min(start.x, p.x)
      const y = Math.min(start.y, p.y)
      const w = Math.abs(p.x - start.x)
      const h = Math.abs(p.y - start.y)
      if (w >= 1 && h >= 1) actions.setPerspectiveCrop(rectQuad({ x, y, w, h }))
    },
    up: () => undefined,
  }
}

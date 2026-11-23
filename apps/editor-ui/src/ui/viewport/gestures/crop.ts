import * as actions from '../../../core/actions.ts'
import { store } from '../../../core/store.ts'
import { cropHandleAt } from '../../CropOverlay.tsx'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function crop(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const W = d.snapshot.width
  const H = d.snapshot.height
  const box = store.state.crop ?? { x: 0, y: 0, w: W, h: H }
  const handle = cropHandleAt(box, start.x, start.y, 10 / d.view.zoom)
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
      if (handle) {
        const x0 = handle[0] < 0 ? p.x : box.x
        const x1 = handle[0] > 0 ? p.x : box.x + box.w
        const y0 = handle[1] < 0 ? p.y : box.y
        const y1 = handle[1] > 0 ? p.y : box.y + box.h
        actions.setCrop(clampBox(x0, y0, x1, y1))
      } else if (inBox) {
        const dx = Math.max(-box.x, Math.min(W - box.x - box.w, Math.round(p.x - start.x)))
        const dy = Math.max(-box.y, Math.min(H - box.y - box.h, Math.round(p.y - start.y)))
        actions.setCrop({ ...box, x: box.x + dx, y: box.y + dy })
      } else actions.setCrop(clampBox(start.x, start.y, p.x, p.y))
    },
    up: () => undefined,
  }
}

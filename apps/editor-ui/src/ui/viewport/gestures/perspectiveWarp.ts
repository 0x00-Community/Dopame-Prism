import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function perspectiveWarpGesture(ctx: GestureContext, mode: 'layout' | 'warp'): Gesture | null {
  const { d, canvas, start } = ctx
  const hit = actions.perspectiveVertexAt(start.x, start.y, d.view.zoom)
  if (hit) {
    return {
      move: (ev) => {
        const p = toDoc(d, canvas, ev)
        actions.movePerspectiveVertex(hit.plane, hit.corner, p.x, p.y)
      },
      up: () => undefined,
    }
  }
  if (mode !== 'layout') return null
  let box: { x: number; y: number; w: number; h: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      box = { x: Math.min(start.x, p.x), y: Math.min(start.y, p.y), w: Math.abs(p.x - start.x), h: Math.abs(p.y - start.y) }
      store.set({ draft: { kind: 'rect', ...box } })
    },
    up: () => {
      store.set({ draft: null })
      if (box) actions.addPerspectivePlane(box.x, box.y, box.w, box.h)
    },
  }
}

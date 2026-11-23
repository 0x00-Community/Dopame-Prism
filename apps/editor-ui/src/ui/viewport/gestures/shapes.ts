import * as actions from '../../../core/actions.ts'
import { snapValue } from '../../../core/guides.ts'
import { store } from '../../../core/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function drawShape(ctx: GestureContext): Gesture {
  const { d, canvas, active, start } = ctx
  const shape = active === 'rectangle' ? 'rect' : active === 'roundedRect' ? 'rounded_rect' : 'ellipse'
  const sx = Math.round(snapValue(d, 'x', start.x))
  const sy = Math.round(snapValue(d, 'y', start.y))
  const fill = store.state.fg
  const radius = store.state.shapeRadius
  let box: { x: number; y: number; w: number; h: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      let dx = Math.round(snapValue(d, 'x', p.x)) - sx
      let dy = Math.round(snapValue(d, 'y', p.y)) - sy
      if (ev.shiftKey) {
        const side = Math.max(Math.abs(dx), Math.abs(dy))
        dx = Math.sign(dx || 1) * side
        dy = Math.sign(dy || 1) * side
      }
      const x0 = ev.altKey ? sx - dx : sx
      const y0 = ev.altKey ? sy - dy : sy
      box = { x: Math.min(x0, sx + dx), y: Math.min(y0, sy + dy), w: Math.abs(sx + dx - x0), h: Math.abs(sy + dy - y0) }
      store.set({ draft: { kind: 'shape', shape, ...box, radius, fill } })
    },
    up: () => {
      const b = box
      store.set({ draft: null })
      if (b && b.w >= 1 && b.h >= 1) actions.createShape(shape, b)
    },
  }
}

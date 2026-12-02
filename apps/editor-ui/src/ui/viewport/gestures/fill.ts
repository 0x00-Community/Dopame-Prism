import { docToScreen } from '../../../model/viewXf.ts'
import * as actions from '../../../actions/index.ts'
import { viewport } from '../../../platform/viewport.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function bucket(ctx: GestureContext): null {
  const { start } = ctx
  actions.floodFill(Math.floor(start.x), Math.floor(start.y))
  return null
}

export function magicEraser(ctx: GestureContext): null {
  const { start } = ctx
  actions.magicErase(Math.floor(start.x), Math.floor(start.y))
  return null
}

export function gradient(ctx: GestureContext): Gesture {
  const { d, canvas, start, guide } = ctx
  const dpr = viewport.dpr
  let end = { x: start.x, y: start.y, cssX: start.cssX, cssY: start.cssY }
  const update = (ev: PointerEvent) => {
    const p = toDoc(d, canvas, ev)
    if (ev.shiftKey) {
      const dx = p.x - start.x
      const dy = p.y - start.y
      const angle = Math.round(Math.atan2(dy, dx) / (Math.PI / 4)) * (Math.PI / 4)
      const len = Math.hypot(dx, dy)
      const x = start.x + Math.cos(angle) * len
      const y = start.y + Math.sin(angle) * len
      const [sx, sy] = docToScreen(d.view, dpr, viewport.width * dpr, viewport.height * dpr, x, y)
      end = { x, y, cssX: sx / dpr, cssY: sy / dpr }
    } else end = p
    guide.current = { x0: start.cssX * dpr, y0: start.cssY * dpr, x1: end.cssX * dpr, y1: end.cssY * dpr }
    viewport.invalidate()
  }
  return {
    move: update,
    up: () => {
      guide.current = null
      viewport.invalidate()
      actions.applyGradient(start.x, start.y, end.x, end.y)
    },
  }
}

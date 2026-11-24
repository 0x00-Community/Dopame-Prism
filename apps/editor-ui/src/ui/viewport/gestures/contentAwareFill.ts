import * as actions from '../../../core/actions.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function sampleBrushGesture(ctx: GestureContext): Gesture | null {
  const { d, canvas, start, e } = ctx
  const add = !e.altKey
  actions.paintSample(start.x, start.y, add)
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      actions.paintSample(p.x, p.y, add)
    },
    up: () => undefined,
  }
}

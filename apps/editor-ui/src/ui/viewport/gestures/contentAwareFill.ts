import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function sampleBrushGesture(ctx: GestureContext): Gesture | null {
  const { d, canvas, start, e } = ctx
  const add = !e.altKey
  let last = start
  actions.paintSample(start.x, start.y, add)
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      const step = Math.max(1, (store.state.caFill?.brush ?? 40) / 4)
      const n = Math.max(1, Math.ceil(Math.hypot(p.x - last.x, p.y - last.y) / step))
      for (let i = 1; i <= n; i++) actions.paintSample(last.x + ((p.x - last.x) * i) / n, last.y + ((p.y - last.y) * i) / n, add)
      last = p
    },
    up: () => undefined,
  }
}

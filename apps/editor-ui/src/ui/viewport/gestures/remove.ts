import * as actions from '../../../actions/index.ts'
import { DabPath } from '../../../paint/dabs.ts'
import { store } from '../../../state/store.ts'
import { samplesOf, toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function removeGesture(ctx: GestureContext): Gesture | null {
  const { d, canvas, start } = ctx
  const size = Math.max(1, store.state.brush.size)
  if (!actions.beginRemoveStroke(size)) return null
  const path = new DabPath(size, 0.25)
  let last = { x: start.x, y: start.y }
  actions.addRemoveDabs(path.add(start.x, start.y))
  return {
    move: (ev) => {
      const added: number[] = []
      for (const s of samplesOf(ev)) {
        last = toDoc(d, canvas, s)
        added.push(...path.add(last.x, last.y))
      }
      actions.addRemoveDabs(added)
    },
    up: () => {
      const n = path.all.length
      const tx = path.all[n - 2] ?? last.x
      const ty = path.all[n - 1] ?? last.y
      if (Math.hypot(tx - last.x, ty - last.y) > 0.5) actions.addRemoveDabs([last.x, last.y])
      actions.endRemoveStroke()
    },
  }
}

import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { bounds as textBounds } from '../../../paint/text.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function typeTool(ctx: GestureContext, mask = false): Gesture | null {
  const { d, start, canvas } = ctx
  const edit = store.state.textEdit
  if (edit) {
    const b = edit.spec.box ? { x: edit.spec.x, y: edit.spec.y, w: edit.spec.box.w, h: edit.spec.box.h } : textBounds(edit.spec)
    if (start.x >= b.x && start.x <= b.x + b.w && start.y >= b.y && start.y <= b.y + b.h) return null
    actions.commitText()
    return null
  }
  const hit = mask ? undefined : [...d.layers].reverse().find((n) => n.kind === 'text' && n.visible && start.x >= n.bounds.x && start.x <= n.bounds.x + n.bounds.w && start.y >= n.bounds.y && start.y <= n.bounds.y + n.bounds.h)
  if (hit) {
    actions.editTextLayer(hit.id)
    return null
  }
  let box: { x: number; y: number; w: number; h: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      const x = Math.round(Math.min(start.x, p.x))
      const y = Math.round(Math.min(start.y, p.y))
      const w = Math.round(Math.abs(p.x - start.x))
      const h = Math.round(Math.abs(p.y - start.y))
      box = Math.max(w, h) * d.view.zoom >= 4 ? { x, y, w, h } : null
      store.set({ draft: box ? { kind: 'rect', ...box } : null })
    },
    up: () => {
      store.set({ draft: null })
      if (box && box.w >= 2 && box.h >= 2) actions.beginText(box.x, box.y, { w: box.w, h: box.h }, mask)
      else actions.beginText(start.x, start.y, undefined, mask)
    },
  }
}

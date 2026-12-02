import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { bounds as textBounds, knownLayout } from '../../../paint/text.ts'
import { toDoc, type Gesture } from '../input.ts'
import { typeLayerAt } from '../../../model/layerTree.ts'
import type { GestureContext } from './context.ts'
import type { LayerNode, Rect } from '../../../model/types.ts'

function glyphBox(n: LayerNode): Rect | null {
  if (!n.text) return null
  if (n.text.box || knownLayout(n.text) || n.bounds.w <= 0 || n.bounds.h <= 0) return textBounds(n.text)
  return n.bounds
}

export function typeTool(ctx: GestureContext, mask = false, vertical = false): Gesture | null {
  const { d, start, canvas } = ctx
  const edit = store.state.textEdit
  if (edit) {
    const b = textBounds(edit.spec)
    if (start.x >= b.x && start.x <= b.x + b.w && start.y >= b.y && start.y <= b.y + b.h) return null
    actions.commitText()
    return null
  }
  const hit = mask ? null : typeLayerAt(d.layers, start.x, start.y, glyphBox)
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
      if (box && box.w >= 2 && box.h >= 2) actions.beginText(box.x, box.y, { w: box.w, h: box.h }, mask, vertical)
      else actions.beginText(start.x, start.y, undefined, mask, vertical)
    },
  }
}

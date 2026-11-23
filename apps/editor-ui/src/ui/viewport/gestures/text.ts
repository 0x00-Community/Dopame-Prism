import * as actions from '../../../core/actions.ts'
import { store } from '../../../core/store.ts'
import { bounds as textBounds } from '../../../tools/text.ts'
import type { GestureContext } from './context.ts'

export function typeTool(ctx: GestureContext): null {
  const { d, start } = ctx
  const edit = store.state.textEdit
  if (edit) {
    const b = textBounds(edit.spec)
    if (start.x >= b.x && start.x <= b.x + b.w && start.y >= b.y && start.y <= b.y + b.h) return null
    actions.commitText()
    return null
  }
  const hit = [...d.layers].reverse().find((n) => n.kind === 'text' && n.visible && start.x >= n.bounds.x && start.x <= n.bounds.x + n.bounds.w && start.y >= n.bounds.y && start.y <= n.bounds.y + n.bounds.h)
  if (hit) actions.editTextLayer(hit.id)
  else actions.beginText(start.x, start.y)
  return null
}

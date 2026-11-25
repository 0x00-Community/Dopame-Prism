import * as actions from '../../../actions/index.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function noteGesture(ctx: GestureContext): Gesture | null {
  const { d, canvas, start } = ctx
  const hit = actions.annotations.noteAt(start.x, start.y, d.view.zoom)
  if (hit < 0) {
    actions.annotations.addNote(start.x, start.y)
    return null
  }
  actions.annotations.selectNote(hit)
  const note = actions.annotations.notesOf()[hit]!
  let end = start
  return {
    move: (ev) => {
      end = toDoc(d, canvas, ev)
    },
    up: () => {
      if (Math.hypot((end.x - start.x) * d.view.zoom, (end.y - start.y) * d.view.zoom) > 3) actions.annotations.moveNote(hit, note.x + end.x - start.x, note.y + end.y - start.y)
    },
  }
}

export function countGesture(ctx: GestureContext): Gesture | null {
  const { d, start, e } = ctx
  const hit = actions.annotations.countPointAt(start.x, start.y, d.view.zoom)
  if (hit >= 0 && e.altKey) actions.annotations.removeCountPoint(hit)
  else if (hit < 0) actions.annotations.addCountPoint(start.x, start.y)
  return null
}

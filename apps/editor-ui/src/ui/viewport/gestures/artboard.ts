import * as actions from '../../../actions/index.ts'
import { viewport } from '../../../platform/viewport.ts'
import { dragRect, hitArtboard, isArtboard, resizeArtboard } from '../../../model/artboard.ts'
import { carriedIds } from '../../../model/layerTree.ts'
import { store } from '../../../state/store.ts'
import { showHud, signedPx } from '../../overlays/hud.tsx'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export const ARTBOARD_REACH = 8

export function artboardTool(ctx: GestureContext): Gesture | null {
  const { d, canvas, start } = ctx
  const radius = ARTBOARD_REACH / d.view.zoom
  const selected = actions.selectedArtboard(d)
  const hit = hitArtboard(d.layers, selected, start.x, start.y, radius)
  if (hit?.kind === 'add') {
    void actions.addArtboardBeside(hit.id, hit.side)
    return null
  }
  if (hit?.kind === 'handle') {
    const board = d.layers.find((n) => n.id === hit.id)
    if (!isArtboard(board)) return null
    const from = board.artboard.rect
    let rect = from
    return {
      move: (ev) => {
        const p = toDoc(d, canvas, ev)
        rect = resizeArtboard(from, hit.handle, p.x - start.x, p.y - start.y, ev.shiftKey)
        store.set({ artboardDraft: { id: hit.id, rect } })
        showHud([`W: ${rect.w} px`, `H: ${rect.h} px`], ev)
        viewport.invalidate()
      },
      up: () => {
        const changed = rect.x !== from.x || rect.y !== from.y || rect.w !== from.w || rect.h !== from.h
        const done = () => store.set({ artboardDraft: null })
        if (!changed) return done()
        void actions.setArtboard(hit.id, { rect }, 'Resize Artboard').finally(done)
      },
    }
  }
  if (hit) {
    d.setActive(hit.id)
    const carried = carriedIds(d.layers, [hit.id])
    let dx = 0
    let dy = 0
    const offset = (x: number, y: number) => {
      for (const id of carried) d.display.setOffset(id, x, y)
      d.display.setOffset(hit.id, x, y)
      store.set({ layerOffset: x === 0 && y === 0 ? null : { ids: [...carried, hit.id], dx: x, dy: y } })
    }
    return {
      move: (ev) => {
        const p = toDoc(d, canvas, ev)
        dx = Math.round(p.x - start.x)
        dy = Math.round(p.y - start.y)
        if (ev.shiftKey) {
          if (Math.abs(dx) > Math.abs(dy)) dy = 0
          else dx = 0
        }
        offset(dx, dy)
        showHud([`ΔX: ${signedPx(dx)}`, `ΔY: ${signedPx(dy)}`], ev)
        viewport.invalidate()
      },
      up: () => {
        if (dx === 0 && dy === 0) return
        void actions.moveArtboard(hit.id, dx, dy, () => offset(0, 0)).finally(() => {
          offset(0, 0)
          viewport.invalidate()
        })
      },
    }
  }
  let rect = dragRect(start.x, start.y, start.x, start.y)
  let dragged = false
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      dragged = dragged || Math.hypot(p.x - start.x, p.y - start.y) * d.view.zoom > 3
      rect = dragRect(start.x, start.y, p.x, p.y)
      store.set({ artboardDraft: { id: null, rect } })
      showHud([`W: ${rect.w} px`, `H: ${rect.h} px`], ev)
      viewport.invalidate()
    },
    up: () => {
      const done = () => store.set({ artboardDraft: null })
      if (!dragged || rect.w < 2 || rect.h < 2) return done()
      const o = store.state.artboardOptions
      void actions.createArtboard({ rect, background: o.background, color: o.color }).finally(done)
    },
  }
}

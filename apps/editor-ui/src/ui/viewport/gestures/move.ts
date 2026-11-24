import * as actions from '../../../core/actions.ts'
import { carriedIds, contentBounds } from '../../../core/layerTree.ts'
import { moveGuide, snapShift, type guideAt } from '../../../core/guides.ts'
import { store } from '../../../core/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

export function movePixels(ctx: GestureContext, layerId: string): Gesture {
  const { d, canvas, start } = ctx
  const fill = actions.backgroundFill(d, layerId)
  let dx = 0
  let dy = 0
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      dx = Math.round(p.x - start.x)
      dy = Math.round(p.y - start.y)
      if (ev.shiftKey) {
        if (Math.abs(dx) > Math.abs(dy)) dy = 0
        else dx = 0
      }
      d.display.setFloat({ dx, dy, fill })
      store.set({ draft: { kind: 'move', dx, dy } })
      actions.viewport.invalidate()
    },
    up: () => {
      void actions.moveSelectedPixels(layerId, dx, dy).finally(() => {
        d.display.setFloat(null)
        store.set({ draft: null })
        actions.viewport.invalidate()
      })
    },
  }
}

export function dragGuide(ctx: GestureContext, guideHit: NonNullable<ReturnType<typeof guideAt>>): Gesture {
  const { d, canvas, start } = ctx
  let pos = guideHit.axis === 'h' ? Math.round(start.y) : Math.round(start.x)
  store.set({ guideDrag: { axis: guideHit.axis, pos, index: guideHit.index } })
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      pos = guideHit.axis === 'h' ? Math.round(p.y) : Math.round(p.x)
      store.set({ guideDrag: { axis: guideHit.axis, pos, index: guideHit.index } })
    },
    up: () => {
      store.set({ guideDrag: null })
      const size = guideHit.axis === 'h' ? d.snapshot.height : d.snapshot.width
      moveGuide(d, guideHit.axis, guideHit.index, pos < 0 || pos > size ? null : pos)
    },
  }
}

export function moveLayers(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  let dx = 0
  let dy = 0
  const moving = d.selectedTop
  const movingBounds = moving
    .map((id) => d.layers.find((l) => l.id === id))
    .map((n) => (n ? contentBounds(n) : undefined))
    .filter((b): b is NonNullable<typeof b> => !!b && b.w > 0 && b.h > 0)
  const mb = movingBounds.length
    ? (() => {
        const x = Math.min(...movingBounds.map((b) => b.x))
        const y = Math.min(...movingBounds.map((b) => b.y))
        return { x, y, w: Math.max(...movingBounds.map((b) => b.x + b.w)) - x, h: Math.max(...movingBounds.map((b) => b.y + b.h)) - y }
      })()
    : null
  const carried = carriedIds(d.layers, moving)
  const hidden = carried.filter((id) => d.layers.find((n) => n.id === id)?.outside)
  const offset = (x: number, y: number) => {
    for (const id of carried) d.display.setOffset(id, x, y)
    if (x === 0 && y === 0) d.clearGhosts()
    else for (const id of hidden) d.setGhost(id, x, y)
  }
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      dx = Math.round(p.x - start.x)
      dy = Math.round(p.y - start.y)
      if (mb) {
        dx += snapShift(d, 'x', [mb.x + dx, mb.x + mb.w / 2 + dx, mb.x + mb.w + dx])
        dy += snapShift(d, 'y', [mb.y + dy, mb.y + mb.h / 2 + dy, mb.y + mb.h + dy])
      }
      if (ev.shiftKey) {
        if (Math.abs(dx) > Math.abs(dy)) dy = 0
        else dx = 0
      }
      offset(dx, dy)
      actions.viewport.invalidate()
    },
    up: () => {
      if (dx === 0 && dy === 0) return
      void actions.translateLayer(moving, dx, dy, () => offset(0, 0)).finally(() => {
        offset(0, 0)
        actions.viewport.invalidate()
      })
    },
  }
}

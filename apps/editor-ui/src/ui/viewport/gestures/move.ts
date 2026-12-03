import * as actions from '../../../actions/index.ts'
import { viewport } from '../../../platform/viewport.ts'
import { carriedIds, contentBounds } from '../../../model/layerTree.ts'
import { selectGuide, snapShift, type GuideRef } from '../../../actions/index.ts'
import { trackGuide } from './guide.ts'
import { store } from '../../../state/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import { showHud, signedPx } from '../../overlays/hud.tsx'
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
      showHud([`ΔX: ${signedPx(dx)}`, `ΔY: ${signedPx(dy)}`], ev)
      viewport.invalidate()
    },
    up: () => {
      void actions.moveSelectedPixels(layerId, dx, dy).finally(() => {
        d.display.setFloat(null)
        store.set({ draft: null })
        viewport.invalidate()
      })
    },
  }
}

export function dragGuide(ctx: GestureContext, hit: GuideRef): Gesture {
  const { e, d, canvas, lastDown } = ctx
  const now = performance.now()
  const last = lastDown.current
  const double = now - last.t < 350 && Math.hypot(e.clientX - last.x, e.clientY - last.y) < 5
  lastDown.current = { x: e.clientX, y: e.clientY, t: double ? 0 : now }
  selectGuide(d, hit)
  if (double) return { move: () => undefined, up: () => store.set({ dialog: 'editGuide' }) }
  return trackGuide(d, canvas, hit.axis, hit)
}

export function moveLayers(ctx: GestureContext): Gesture {
  const { d, canvas, start, e } = ctx
  let dx = 0
  let dy = 0
  let moving: readonly string[] = d.withLinked(d.selectedTop)
  let mb: { x: number; y: number; w: number; h: number } | null = null
  let carried: string[] = []
  let hidden: string[] = []
  const prepare = (ids: readonly string[]) => {
    moving = ids
    const boxes = ids
      .map((id) => d.layers.find((l) => l.id === id))
      .map((n) => (n ? contentBounds(n) : undefined))
      .filter((b): b is NonNullable<typeof b> => !!b && b.w > 0 && b.h > 0)
    if (boxes.length) {
      const x = Math.min(...boxes.map((b) => b.x))
      const y = Math.min(...boxes.map((b) => b.y))
      mb = { x, y, w: Math.max(...boxes.map((b) => b.x + b.w)) - x, h: Math.max(...boxes.map((b) => b.y + b.h)) - y }
    } else mb = null
    carried = carriedIds(d.layers, ids)
    hidden = carried.filter((id) => d.layers.find((n) => n.id === id)?.outside)
    for (const id of hidden) d.prepareGhost(id)
  }
  const node = d.activeLayer
  const part: 'layer' | 'mask' | 'vector_mask' =
    d.maskTarget && !d.filterMaskTarget && node?.mask && node.mask.linked === false
      ? 'mask'
      : node?.vector_mask && node.vector_mask.linked === false && actions.vectorMaskTargeted(d, store.state.activePath)
        ? 'vector_mask'
        : 'layer'
  const offset = (x: number, y: number) => {
    if (part !== 'layer') {
      store.set({ layerOffset: x === 0 && y === 0 || part === 'mask' ? null : { ids: [node!.id], dx: x, dy: y } })
      return
    }
    const boards = moving.filter((id) => !!d.layers.find((n) => n.id === id)?.artboard)
    for (const id of [...carried, ...boards]) d.display.setOffset(id, x, y)
    store.set({ layerOffset: x === 0 && y === 0 ? null : { ids: [...carried, ...boards], dx: x, dy: y } })
    if (x === 0 && y === 0) d.clearGhosts()
    else for (const id of hidden) d.setGhost(id, x, y)
  }
  const auto = store.state.moveOptions.auto !== (e.metaKey || e.ctrlKey)
  let ready: Promise<void> = Promise.resolve()
  if (auto) {
    ready = d.layersAt(Math.floor(start.x), Math.floor(start.y)).then((hits) => {
      let id = hits[0]
      if (!id) return
      if (store.state.moveOptions.target === 'group') {
        let node = d.layers.find((n) => n.id === id)
        while (node?.parent_id) node = d.layers.find((n) => n.id === node!.parent_id) ?? undefined
        id = node?.id ?? id
      }
      d.setActive(id)
      prepare(d.withLinked([id]))
      if (dx !== 0 || dy !== 0) offset(dx, dy)
      viewport.invalidate()
    })
  } else prepare(moving)
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      dx = Math.round(p.x - start.x)
      dy = Math.round(p.y - start.y)
      const box = mb
      if (box) {
        dx += snapShift(d, 'x', [box.x + dx, box.x + box.w / 2 + dx, box.x + box.w + dx], carried)
        dy += snapShift(d, 'y', [box.y + dy, box.y + box.h / 2 + dy, box.y + box.h + dy], carried)
      }
      if (ev.shiftKey) {
        if (Math.abs(dx) > Math.abs(dy)) dy = 0
        else dx = 0
      }
      offset(dx, dy)
      showHud([`ΔX: ${signedPx(dx)}`, `ΔY: ${signedPx(dy)}`], ev)
      viewport.invalidate()
    },
    up: () => {
      void ready.then(() => {
        if (dx === 0 && dy === 0) return
        void actions.translateLayer(part === 'layer' ? moving : [node!.id], dx, dy, () => offset(0, 0), part).finally(() => {
          offset(0, 0)
          viewport.invalidate()
        })
      })
    },
  }
}

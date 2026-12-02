import * as actions from '../../../actions/index.ts'
import { viewport } from '../../../platform/viewport.ts'
import { store } from '../../../state/store.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'
import { floatingPanels } from '../../../state/panels.ts'

export function sampleColorRange(ctx: GestureContext): null {
  const { e, start } = ctx
  actions.sampleColorRange(start.x, start.y, e.shiftKey)
  return null
}

export function adjustPick(ctx: GestureContext): null {
  actions.adjustPickAt(ctx.start.x, ctx.start.y)
  return null
}

export function colorSampler(ctx: GestureContext): null {
  const { e, d, start } = ctx
  const x = Math.floor(start.x)
  const y = Math.floor(start.y)
  const list = store.state.samplers
  if (e.altKey) {
    const reach = 8 / d.view.zoom
    const i = list.findIndex((s) => Math.hypot(s.x - x, s.y - y) <= reach)
    if (i >= 0) store.set({ samplers: list.filter((_, k) => k !== i) })
  } else if (list.length < 4 && x >= 0 && y >= 0 && x < d.snapshot.width && y < d.snapshot.height) {
    store.set((s) => ({ samplers: [...s.samplers, { x, y }], panels: floatingPanels(s, 'info', true) }))
  }
  viewport.invalidate()
  return null
}

export function ruler(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const x0 = start.x
  const y0 = start.y
  store.set({ ruler: { x0, y0, x1: x0, y1: y0 } })
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      let x1 = p.x
      let y1 = p.y
      if (ev.shiftKey) {
        const step = Math.PI / 4
        const a = Math.round(Math.atan2(y1 - y0, x1 - x0) / step) * step
        const len = Math.hypot(x1 - x0, y1 - y0)
        x1 = x0 + Math.cos(a) * len
        y1 = y0 + Math.sin(a) * len
      }
      store.set({ ruler: { x0, y0, x1, y1 } })
      viewport.invalidate()
    },
    up: () => undefined,
  }
}

export function eyedropper(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const pick = (p: { x: number; y: number }) => {
    const x = Math.floor(p.x)
    const y = Math.floor(p.y)
    if (x < 0 || y < 0 || x >= d.snapshot.width || y >= d.snapshot.height) return
    const { size, source } = store.state.eyedropper
    void d.sampleArea(x, y, size, source === 'layer' ? d.activeLayerId : null).then((rgb) => store.set({ fg: rgb }))
  }
  pick(start)
  return { move: (ev) => pick(toDoc(d, canvas, ev)), up: () => undefined }
}

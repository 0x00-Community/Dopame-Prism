import * as actions from '../../../actions/index.ts'
import { snapValue } from '../../../actions/guides.ts'
import { store } from '../../../state/store.ts'
import { fitShape } from '../../../state/presets/customShapes.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

const EQUILATERAL = Math.sqrt(3) / 2

export function drawShape(ctx: GestureContext): Gesture {
  const { d, canvas, active, start } = ctx
  const kinds = { rectangle: 'rect', roundedRect: 'rounded_rect', polygonShape: 'polygon', lineShape: 'line', triangleShape: 'triangle' } as const
  const shape = active in kinds ? kinds[active as keyof typeof kinds] : 'ellipse'
  const extra =
    shape === 'polygon' ? { sides: store.state.shapeSides, star: store.state.shapeStar } : shape === 'line' ? { weight: store.state.lineWeight } : {}
  const sx = Math.round(snapValue(d, 'x', start.x))
  const sy = Math.round(snapValue(d, 'y', start.y))
  const fill = store.state.fg
  const radius = shape === 'triangle' ? store.state.triangleRadius : store.state.shapeRadius
  let box: { x: number; y: number; w: number; h: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      let dx = Math.round(snapValue(d, 'x', p.x)) - sx
      let dy = Math.round(snapValue(d, 'y', p.y)) - sy
      if (ev.shiftKey && shape === 'triangle') {
        const w = Math.max(Math.abs(dx), Math.abs(dy) / EQUILATERAL)
        dx = Math.sign(dx || 1) * w
        dy = Math.sign(dy || 1) * Math.round(w * EQUILATERAL)
      } else if (ev.shiftKey) {
        const side = Math.max(Math.abs(dx), Math.abs(dy))
        dx = Math.sign(dx || 1) * side
        dy = Math.sign(dy || 1) * side
      }
      if (shape === 'line') {
        const ex = p.x - start.x
        const ey = p.y - start.y
        const snap = ev.shiftKey ? Math.round(Math.atan2(ey, ex) / (Math.PI / 4)) * (Math.PI / 4) : null
        const len = Math.hypot(ex, ey)
        box = snap === null ? { x: start.x, y: start.y, w: ex, h: ey } : { x: start.x, y: start.y, w: Math.cos(snap) * len, h: Math.sin(snap) * len }
        store.set({ draft: { kind: 'shape', shape, ...box, radius, fill, ...extra } })
        return
      }
      const x0 = ev.altKey ? sx - dx : sx
      const y0 = ev.altKey ? sy - dy : sy
      box = { x: Math.min(x0, sx + dx), y: Math.min(y0, sy + dy), w: Math.abs(sx + dx - x0), h: Math.abs(sy + dy - y0) }
      store.set({ draft: { kind: 'shape', shape, ...box, radius, fill, ...extra } })
    },
    up: () => {
      const b = box
      store.set({ draft: null })
      if (b && (shape === 'line' ? Math.hypot(b.w, b.h) >= 1 : b.w >= 1 && b.h >= 1)) actions.createShape(shape, b)
    },
  }
}

export function drawCustomShape(ctx: GestureContext): Gesture {
  const { d, canvas, start } = ctx
  const shape = actions.currentCustomShape()
  const sx = Math.round(snapValue(d, 'x', start.x))
  const sy = Math.round(snapValue(d, 'y', start.y))
  const fill = store.state.fg
  let box: { x: number; y: number; w: number; h: number } | null = null
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      let dx = Math.round(snapValue(d, 'x', p.x)) - sx
      let dy = Math.round(snapValue(d, 'y', p.y)) - sy
      if (ev.shiftKey) {
        const w = Math.max(Math.abs(dx), Math.abs(dy) * shape.aspect)
        dx = Math.sign(dx || 1) * w
        dy = Math.sign(dy || 1) * (w / shape.aspect)
      }
      const x0 = ev.altKey ? sx - dx : sx
      const y0 = ev.altKey ? sy - dy : sy
      box = { x: Math.min(x0, sx + dx), y: Math.min(y0, sy + dy), w: Math.abs(sx + dx - x0), h: Math.abs(sy + dy - y0) }
      store.set({ draft: { kind: 'customShape', subpaths: fitShape(shape, box), fill } })
    },
    up: () => {
      const b = box
      store.set({ draft: null })
      if (b && b.w >= 1 && b.h >= 1) actions.createCustomShape(b)
    },
  }
}

import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import type { SelectMask, SelectMaskStroke } from '../../../state/types.ts'
import { toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'

function strokeKind(sm: SelectMask, alt: boolean): SelectMaskStroke['kind'] {
  if (sm.tool === 'refine') return 'refine'
  const add = sm.mode === 'add'
  return add !== alt ? 'add' : 'subtract'
}

export function selectMaskStroke(ctx: GestureContext, sm: SelectMask): Gesture {
  const { d, canvas, start, e } = ctx
  const kind = strokeKind(sm, e.altKey)
  const points: number[] = [start.x, start.y]
  const live = (): void => {
    const now = store.state.selectMask
    if (now) store.set({ selectMask: { ...now, live: { kind, size: sm.size, points: [...points] } } })
  }
  live()
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      const lx = points[points.length - 2] ?? p.x
      const ly = points[points.length - 1] ?? p.y
      if (Math.hypot(p.x - lx, p.y - ly) < Math.max(1, sm.size / 10)) return
      points.push(p.x, p.y)
      live()
    },
    up: () => {
      const now = store.state.selectMask
      if (!now) return
      const stroke: SelectMaskStroke = { kind, size: sm.size, points: points.map((v) => Math.round(v * 10) / 10) }
      actions.setSelectMask({ strokes: [...now.strokes, stroke], live: null, pending: stroke })
    },
  }
}

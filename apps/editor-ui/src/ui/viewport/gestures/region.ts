import * as actions from '../../../actions/index.ts'
import { store } from '../../../state/store.ts'
import { DabPath } from '../../../paint/dabs.ts'
import { modeOf, toDoc, type Gesture } from '../input.ts'
import type { GestureContext } from './context.ts'
import { notify } from '../../../state/notify.ts'

export function wand(ctx: GestureContext): null {
  const { e, start } = ctx
  actions.magicWand(Math.floor(start.x), Math.floor(start.y), modeOf(e))
  return null
}

export function backgroundEraser(ctx: GestureContext): Gesture | null {
  const { d, start } = ctx
  if (d.maskTarget || d.channelTarget) {
    notify('refusal', 'The background eraser works on layer pixels only.')
    return null
  }
  if (!actions.guardLayer(d, { group: 'use the tool', hidden: 'use the tool', text: 'erasing it', locks: { verb: 'use the background eraser', refuse: ['pixels', 'transparent'] } })) return null
  const path = new DabPath(store.state.eraser.size, 0.25)
  path.add(start.x, start.y)
  return throttledAmend(ctx, path, (dabs, isFirst) => actions.backgroundErase(dabs, isFirst))
}

export function quickSelection(ctx: GestureContext): Gesture {
  const { e, start } = ctx
  const mode = modeOf(e)
  const size = store.state.brush.size
  const path = new DabPath(size, 0.25)
  path.add(start.x, start.y)
  return throttledAmend(ctx, path, (dabs, isFirst) => actions.quickSelect(dabs, size, mode, isFirst), () => {
    if (store.state.select.mode === 'replace') store.set((s) => ({ select: { ...s.select, mode: 'add' } }))
  })
}

function throttledAmend(ctx: GestureContext, path: DabPath, apply: (dabs: number[], isFirst: boolean) => Promise<void>, after?: () => void): Gesture {
  const { d, canvas } = ctx
  let first = true
  let sent = 0
  let busy = false
  let dirty = false
  let timer: ReturnType<typeof setTimeout> | null = null
  const send = () => {
    if (path.all.length === sent) return
    if (busy) {
      dirty = true
      return
    }
    sent = path.all.length
    const dabs = [...path.all]
    const isFirst = first
    first = false
    busy = true
    void apply(dabs, isFirst).finally(() => {
      busy = false
      if (dirty) {
        dirty = false
        send()
      }
    })
  }
  send()
  return {
    move: (ev) => {
      const p = toDoc(d, canvas, ev)
      path.add(p.x, p.y)
      if (!timer) {
        timer = setTimeout(() => {
          timer = null
          send()
        }, 120)
      }
    },
    up: () => {
      if (timer) clearTimeout(timer)
      send()
      after?.()
    },
  }
}

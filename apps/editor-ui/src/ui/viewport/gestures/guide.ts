import { placeGuide, snapToTick, type GuideAxis, type GuideRef } from '../../../actions/guides.ts'
import type { DocumentSession } from '../../../session/session.ts'
import { store } from '../../../state/store.ts'
import { clearHud, px, showHud } from '../../overlays/hud.tsx'
import { toDoc, type Gesture } from '../input.ts'

const flip = (axis: GuideAxis): GuideAxis => (axis === 'h' ? 'v' : 'h')

const within = (el: Element | null | undefined, ev: PointerEvent): boolean => {
  if (!el) return false
  const r = el.getBoundingClientRect()
  return ev.clientX >= r.left && ev.clientX < r.right && ev.clientY >= r.top && ev.clientY < r.bottom
}

export function trackGuide(d: DocumentSession, canvas: HTMLCanvasElement, start: GuideAxis, from: GuideRef | null): Gesture {
  const wrap = canvas.parentElement
  let axis = start
  let pos = 0
  let gone = false
  let moved = false
  const follow = (ev: PointerEvent) => {
    const p = toDoc(d, canvas, ev)
    axis = ev.altKey ? flip(start) : start
    const raw = axis === 'h' ? p.y : p.x
    pos = ev.shiftKey ? snapToTick(raw, d.view.zoom) : Math.round(raw)
    const size = axis === 'h' ? d.snapshot.height : d.snapshot.width
    const overRuler = [...(wrap?.querySelectorAll('.ruler, .ruler-corner') ?? [])].some((el) => within(el, ev))
    gone = overRuler || !within(wrap, ev) || pos < 0 || pos > size
    store.set({ guideDrag: { axis, pos, ...(from ? { from } : {}) } })
    showHud([`${axis === 'h' ? 'Y' : 'X'}: ${px(pos)}`], ev)
  }
  return {
    move: (ev) => {
      moved = true
      follow(ev)
    },
    up: (ev) => {
      const commit = ev.type !== 'pointercancel' && !d.closed && moved
      if (commit) follow(ev)
      store.set({ guideDrag: null })
      clearHud()
      if (!commit) return
      const to = gone ? null : { axis, pos }
      placeGuide(d, from, to)
      if (!from && to) store.set({ showGuides: true, extras: true })
    },
  }
}

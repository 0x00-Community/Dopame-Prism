import { Disposer } from '../../platform/dispose.ts'

export function dragSession(onMove: (e: PointerEvent) => void, onEnd: (e: PointerEvent) => void): () => void {
  const disposer = new Disposer()
  const listen = (type: 'pointermove' | 'pointerup' | 'pointercancel', handler: (e: PointerEvent) => void) => {
    window.addEventListener(type, handler)
    disposer.defer(() => window.removeEventListener(type, handler))
  }
  const end = (e: PointerEvent) => {
    disposer.dispose()
    onEnd(e)
  }
  listen('pointermove', onMove)
  listen('pointerup', end)
  listen('pointercancel', end)
  return () => disposer.dispose()
}

export function dragWithin(el: HTMLElement | null, first: { clientX: number; clientY: number }, apply: (fx: number, fy: number) => void): void {
  if (!el) return
  const box = el.getBoundingClientRect()
  const at = (e: { clientX: number; clientY: number }) =>
    apply(Math.min(1, Math.max(0, (e.clientX - box.left) / box.width)), Math.min(1, Math.max(0, (e.clientY - box.top) / box.height)))
  at(first)
  dragSession(at, () => undefined)
}

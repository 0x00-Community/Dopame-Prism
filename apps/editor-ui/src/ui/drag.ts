import { Disposer } from '../core/dispose.ts'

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

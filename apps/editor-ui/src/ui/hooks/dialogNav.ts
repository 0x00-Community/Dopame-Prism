import * as actions from '../../actions/index.ts'

export function wheelIsZoom(e: { readonly ctrlKey: boolean; readonly metaKey: boolean; readonly altKey: boolean }, wheelZoom: boolean): boolean {
  return (e.ctrlKey || e.metaKey || e.altKey) !== wheelZoom
}

export function wheelView(e: WheelEvent, box: DOMRect, wheelZoom: boolean): void {
  if (wheelIsZoom(e, wheelZoom)) actions.zoomAt(Math.exp(-e.deltaY * 0.01), e.clientX - box.left, e.clientY - box.top)
  else actions.panBy(-e.deltaX, -e.deltaY)
}

import * as actions from '../../actions/index.ts'

export type NavGesture = 'pan' | 'zoomIn' | 'zoomOut'

export interface NavPointer {
  readonly button: number
  readonly metaKey: boolean
  readonly ctrlKey: boolean
  readonly altKey: boolean
}

export const VIEW_COMMANDS: readonly string[] = ['view.zoomIn', 'view.zoomOut', 'view.fitOnScreen', 'view.100Percent']

export function navGesture(e: NavPointer, space: boolean): NavGesture | null {
  if (e.button === 1) return 'pan'
  if (e.button !== 0 || !space) return null
  if (e.metaKey || e.ctrlKey) return e.altKey ? 'zoomOut' : 'zoomIn'
  if (e.altKey) return 'zoomOut'
  return 'pan'
}

export function wheelIsZoom(e: { readonly ctrlKey: boolean; readonly metaKey: boolean; readonly altKey: boolean }, wheelZoom: boolean): boolean {
  return (e.ctrlKey || e.metaKey || e.altKey) !== wheelZoom
}

export function wheelView(e: WheelEvent, box: DOMRect, wheelZoom: boolean): void {
  if (wheelIsZoom(e, wheelZoom)) actions.zoomAt(Math.exp(-e.deltaY * 0.01), e.clientX - box.left, e.clientY - box.top)
  else actions.panBy(-e.deltaX, -e.deltaY)
}

let holders = 0
let space = false

const isText = (t: EventTarget | null): boolean => {
  const el = t as HTMLElement | null
  return !!el && (el.tagName === 'INPUT' || el.tagName === 'TEXTAREA' || el.isContentEditable)
}

const keyDown = (e: KeyboardEvent) => {
  if (e.code === 'Space' && !isText(e.target)) space = true
}
const keyUp = (e: KeyboardEvent) => {
  if (e.code === 'Space') space = false
}
const blur = () => {
  space = false
}

export function holdNavigable(): () => void {
  if (holders++ === 0) {
    window.addEventListener('keydown', keyDown, true)
    window.addEventListener('keyup', keyUp, true)
    window.addEventListener('blur', blur)
  }
  let done = false
  return () => {
    if (done) return
    done = true
    if (--holders > 0) return
    space = false
    window.removeEventListener('keydown', keyDown, true)
    window.removeEventListener('keyup', keyUp, true)
    window.removeEventListener('blur', blur)
  }
}

export const dialogNavigable = (): boolean => holders > 0

export const spaceHeld = (): boolean => space

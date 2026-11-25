import { useEffect, useLayoutEffect, useRef, useState, type ReactNode, type RefObject } from 'react'
import { createPortal } from 'react-dom'

export type PopoverAnchor = RefObject<HTMLElement | null> | { readonly x: number; readonly y: number } | (() => DOMRect | null)
export type PopoverSide = 'below' | 'right' | 'left'

type Entry = { readonly el: () => HTMLElement | null; readonly owner: () => HTMLElement | null; readonly close: () => void }

const stack: Entry[] = []
const MARGIN = 4

const dismissed = new WeakSet<Event>()

export const dismissedPopover = (e: Event): boolean => dismissed.has(e)

let installed = false

function install(): void {
  if (installed) return
  installed = true
  window.addEventListener(
    'pointerdown',
    (e) => {
      const target = e.target as Node
      for (let i = stack.length - 1; i >= 0; i--) {
        const entry = stack[i]!
        if (entry.el()?.contains(target) || entry.owner()?.contains(target)) return
        dismissed.add(e)
        entry.close()
      }
    },
    true,
  )
  window.addEventListener(
    'keydown',
    (e) => {
      if (e.key !== 'Escape' || stack.length === 0) return
      e.preventDefault()
      e.stopImmediatePropagation()
      stack[stack.length - 1]!.close()
    },
    true,
  )
}

function rectOf(anchor: PopoverAnchor): DOMRect | null {
  if (typeof anchor === 'function') return anchor()
  if ('current' in anchor) return anchor.current?.getBoundingClientRect() ?? null
  return new DOMRect(anchor.x, anchor.y, 0, 0)
}

const clamp = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(v, hi))

export type PopupPlace = { readonly left: number; readonly top: number; readonly maxHeight: number }

export function placePopup(r: DOMRect, w: number, h: number, side: PopoverSide, align: 'start' | 'end', gap: number, keepAnchor = false): PopupPlace {
  const vw = window.innerWidth
  const vh = window.innerHeight
  let maxHeight = vh - 2 * MARGIN
  let left: number
  let top: number
  if (side === 'below') {
    left = align === 'end' ? r.right - w : r.left
    const below = vh - MARGIN - (r.bottom + gap)
    const above = r.top - gap - MARGIN
    if (keepAnchor) {
      const down = h <= below || below >= above
      maxHeight = Math.max(0, down ? below : above)
      top = down ? r.bottom + gap : r.top - gap - Math.min(h, maxHeight)
      return { left: clamp(left, MARGIN, vw - w - MARGIN), top, maxHeight }
    }
    top = r.bottom + gap
    const height = Math.min(h, maxHeight)
    if (top + height > vh - MARGIN && above >= height) top = r.top - gap - height
  } else {
    left = side === 'right' ? r.right + gap : r.left - gap - w
    if (side === 'right' && left + w > vw - MARGIN) left = r.left - gap - w
    if (side === 'left' && left < MARGIN) left = r.right + gap
    top = r.top
  }
  const height = Math.min(h, maxHeight)
  return { left: clamp(left, MARGIN, vw - w - MARGIN), top: clamp(top, MARGIN, vh - height - MARGIN), maxHeight }
}

export type ScrollCues = { readonly up: boolean; readonly down: boolean; readonly top: number; readonly bottom: number }

export function useScrollCues(ref: RefObject<HTMLElement | null>): ScrollCues {
  const [cues, setCues] = useState<ScrollCues>({ up: false, down: false, top: 0, bottom: 0 })
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    const update = () => {
      const top = el.scrollTop
      const bottom = top + el.clientHeight
      const up = top > 0
      const down = bottom < el.scrollHeight - 1
      setCues((c) => (c.up === up && c.down === down && c.top === top && c.bottom === bottom ? c : { up, down, top, bottom }))
    }
    update()
    el.addEventListener('scroll', update, { passive: true })
    const watch = new ResizeObserver(update)
    watch.observe(el)
    return () => {
      el.removeEventListener('scroll', update)
      watch.disconnect()
    }
  }, [ref])
  return cues
}

export function ScrollCue({ side, cues }: { side: 'up' | 'down'; cues: ScrollCues }) {
  const on = side === 'up' ? cues.up : cues.down
  if (!on) return null
  return <div className={`scroll-cue ${side}`} aria-hidden="true" style={{ top: side === 'up' ? cues.top : cues.bottom }} />
}

export function Popover({
  anchor,
  side = 'below',
  align = 'start',
  gap = 2,
  owner,
  onClose,
  className,
  minWidth,
  cues = false,
  children,
}: {
  anchor: PopoverAnchor
  side?: PopoverSide
  align?: 'start' | 'end'
  gap?: number
  owner?: RefObject<HTMLElement | null>
  onClose: () => void
  className?: string
  minWidth?: number
  cues?: boolean
  children: ReactNode
}) {
  const ref = useRef<HTMLDivElement>(null)
  const scroll = useScrollCues(ref)
  const [pos, setPos] = useState<PopupPlace | null>(null)
  const close = useRef(onClose)
  close.current = onClose
  const anchorRef = useRef(anchor)
  anchorRef.current = anchor
  useEffect(() => {
    install()
    const self = anchorRef.current
    const entry: Entry = {
      el: () => ref.current,
      owner: () => owner?.current ?? (typeof self === 'object' && 'current' in self ? self.current : null),
      close: () => close.current(),
    }
    stack.push(entry)
    return () => {
      const i = stack.indexOf(entry)
      if (i >= 0) stack.splice(i, 1)
    }
  }, [owner])
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    const update = () => {
      const r = rectOf(anchorRef.current)
      if (!r) return
      const next = placePopup(r, el.offsetWidth, el.scrollHeight, side, align, gap)
      setPos((p) => (p && p.left === next.left && p.top === next.top && p.maxHeight === next.maxHeight ? p : next))
    }
    update()
    const watch = new ResizeObserver(update)
    watch.observe(el)
    window.addEventListener('resize', update)
    return () => {
      watch.disconnect()
      window.removeEventListener('resize', update)
    }
  }, [side, align, gap])
  return createPortal(
    <div
      ref={ref}
      className={className ? `popover ${className}` : 'popover'}
      style={pos ? { left: pos.left, top: pos.top, maxHeight: pos.maxHeight, minWidth } : { left: 0, top: 0, visibility: 'hidden', minWidth }}
      onContextMenu={(e) => e.preventDefault()}
    >
      {cues ? <ScrollCue side="up" cues={scroll} /> : null}
      {children}
      {cues ? <ScrollCue side="down" cues={scroll} /> : null}
    </div>,
    document.body,
  )
}

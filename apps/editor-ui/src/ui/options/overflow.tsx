import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from 'react'
import { Popover } from '../widgets/popover.tsx'
import { overflowCut } from './overflowCut.ts'

const MORE_WIDTH = 24
const FOCUSABLE = 'input:not([disabled]), button:not([disabled]), [tabindex="0"]'

function rowOf(host: HTMLElement | null | undefined): HTMLElement | null {
  const el = host?.firstElementChild
  return el instanceof HTMLElement ? el : null
}

function mark(row: HTMLElement | null, attr: 'data-overflow' | 'data-overflow-shown', from: number, to: number): void {
  if (!row) return
  const kids = [...row.children]
  for (let i = 0; i < kids.length; i++) {
    const on = i >= from && i < to
    if (on !== kids[i]!.hasAttribute(attr)) kids[i]!.toggleAttribute(attr, on)
  }
}

function firstField(host: HTMLElement | null): HTMLElement | null {
  const row = rowOf(host)
  if (!row) return null
  for (const c of row.children) {
    if (c.hasAttribute('data-overflow-shown') || !(c instanceof HTMLElement)) continue
    const hit = c.matches(FOCUSABLE) ? c : c.querySelector<HTMLElement>(FOCUSABLE)
    if (hit) return hit
  }
  return null
}

export function OverflowStrip({ children }: { children: (measure: () => void) => ReactNode }) {
  const frame = useRef<HTMLDivElement>(null)
  const more = useRef<HTMLButtonElement>(null)
  const popup = useRef<HTMLDivElement>(null)
  const cut = useRef<number | null>(null)
  const [hidden, setHidden] = useState<number | null>(null)
  const [open, setOpen] = useState(false)
  const frameId = useRef(0)
  const markPopup = () => mark(rowOf(popup.current), 'data-overflow-shown', 0, cut.current ?? Infinity)
  const measureNow = () => {
    const row = rowOf(frame.current)
    if (!row) return
    const box = row.getBoundingClientRect()
    const edges = [...row.children].map((c) => {
      const r = c.getBoundingClientRect()
      return { left: r.left - box.left, right: r.right - box.left }
    })
    const at = overflowCut(edges, row.clientWidth, row.scrollWidth, MORE_WIDTH)
    cut.current = at
    mark(row, 'data-overflow', at ?? Infinity, Infinity)
    markPopup()
    setHidden(at === null ? null : edges.length - at)
    if (at === null) setOpen(false)
  }
  const measure = () => {
    measureNow()
    cancelAnimationFrame(frameId.current)
    frameId.current = requestAnimationFrame(measureNow)
  }
  useLayoutEffect(() => () => cancelAnimationFrame(frameId.current), [])
  useLayoutEffect(() => {
    if (open) markPopup()
  }, [open])
  useEffect(() => {
    const el = frame.current
    if (!el) return
    const watch = new ResizeObserver(measure)
    watch.observe(el)
    return () => watch.disconnect()
  }, [])
  const close = () => {
    const inside = !!popup.current?.contains(document.activeElement)
    setOpen(false)
    if (inside) more.current?.focus()
  }
  return (
    <div className="options-frame" ref={frame}>
      {children(measure)}
      {hidden !== null ? (
        <button
          ref={more}
          className={open ? 'options-more right open' : 'options-more right'}
          title="More options"
          aria-label={`${hidden} more options`}
          aria-haspopup="dialog"
          aria-expanded={open}
          onClick={(e) => {
            if (open) return close()
            setOpen(true)
            if (e.detail === 0) requestAnimationFrame(() => requestAnimationFrame(() => firstField(popup.current)?.focus()))
          }}
        >
          »
        </button>
      ) : null}
      {open && hidden !== null ? (
        <Popover anchor={more} align="end" onClose={close} className="options-overflow">
          <div ref={popup} role="dialog" aria-label="More options">
            {children(markPopup)}
          </div>
        </Popover>
      ) : null}
    </div>
  )
}

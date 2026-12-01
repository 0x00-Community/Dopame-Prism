import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from 'react'

const STEP = 0.75

export function OverflowStrip({ children }: { children: (measure: () => void) => ReactNode }) {
  const frame = useRef<HTMLDivElement>(null)
  const [edges, setEdges] = useState({ left: false, right: false })
  const bar = () => frame.current?.firstElementChild as HTMLElement | null | undefined
  const frameId = useRef(0)
  const measureNow = () => {
    const el = bar()
    if (!el) return
    const left = el.scrollLeft > 1
    const right = el.scrollLeft + el.clientWidth < el.scrollWidth - 1
    setEdges((e) => (e.left === left && e.right === right ? e : { left, right }))
  }
  const measure = () => {
    measureNow()
    cancelAnimationFrame(frameId.current)
    frameId.current = requestAnimationFrame(measureNow)
  }
  useLayoutEffect(() => () => cancelAnimationFrame(frameId.current), [])
  useEffect(() => {
    const el = frame.current
    if (!el) return
    const watch = new ResizeObserver(measure)
    watch.observe(el)
    return () => watch.disconnect()
  }, [])
  const scroll = (dir: -1 | 1) => {
    const el = bar()
    if (!el) return
    el.scrollLeft = Math.max(0, Math.min(el.scrollWidth - el.clientWidth, el.scrollLeft + dir * Math.round(el.clientWidth * STEP)))
    measure()
  }
  return (
    <div
      className="options-frame"
      ref={frame}
      onScrollCapture={measure}
      onWheel={(e) => {
        const el = bar()
        if (!el || el.scrollWidth <= el.clientWidth || Math.abs(e.deltaY) <= Math.abs(e.deltaX)) return
        el.scrollLeft += e.deltaY
        measure()
      }}
      onFocusCapture={(e) => {
        const el = bar()
        const target = e.target as HTMLElement
        if (!el || !el.contains(target)) return
        const box = el.getBoundingClientRect()
        const t = target.getBoundingClientRect()
        if (t.right > box.right) el.scrollLeft += t.right - box.right + 24
        else if (t.left < box.left) el.scrollLeft -= box.left - t.left + 24
        measure()
      }}
    >
      {children(measure)}
      {edges.left ? (
        <button className="options-more left" title="Show earlier options" aria-label="Show earlier options" onClick={() => scroll(-1)}>
          «
        </button>
      ) : null}
      {edges.right ? (
        <button className="options-more right" title="More options" aria-label="More options" onClick={() => scroll(1)}>
          »
        </button>
      ) : null}
    </div>
  )
}

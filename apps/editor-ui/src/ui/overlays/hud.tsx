import { useLayoutEffect, useRef, useState } from 'react'
import { createPortal } from 'react-dom'
import { store, useApp } from '../../state/store.ts'

const OFFSET = 16
const MARGIN = 4

export function showHud(lines: readonly string[], at: { readonly clientX: number; readonly clientY: number }): void {
  store.set({ pointerHud: { lines, x: at.clientX, y: at.clientY } })
}

export function clearHud(): void {
  if (store.state.pointerHud) store.set({ pointerHud: null })
}

export const px = (v: number): string => `${Math.round(v)} px`

export const signedPx = (v: number): string => `${v > 0 ? '+' : v < 0 ? '−' : ''}${Math.abs(Math.round(v))} px`

export const degrees = (radians: number): string => {
  let d = ((radians * 180) / Math.PI) % 360
  if (d > 180) d -= 360
  if (d <= -180) d += 360
  const v = Math.round(d * 10) / 10
  return `${v < 0 ? '−' : ''}${Math.abs(v).toFixed(1)}°`
}

export const percent = (v: number): string => `${(Math.abs(v) * 100).toFixed(1)}%`

export function PointerHud() {
  const hud = useApp((s) => s.pointerHud)
  const ref = useRef<HTMLDivElement>(null)
  const [size, setSize] = useState({ w: 0, h: 0 })
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    const w = el.offsetWidth
    const h = el.offsetHeight
    if (w !== size.w || h !== size.h) setSize({ w, h })
  })
  if (!hud) return null
  const vw = window.innerWidth
  const vh = window.innerHeight
  let left = hud.x + OFFSET
  let top = hud.y + OFFSET
  if (left + size.w > vw - MARGIN) left = hud.x - OFFSET - size.w
  if (top + size.h > vh - MARGIN) top = hud.y - OFFSET - size.h
  return createPortal(
    <div ref={ref} className="pointer-hud" role="status" aria-live="off" style={{ left: Math.max(MARGIN, left), top: Math.max(MARGIN, top) }}>
      {hud.lines.map((line, i) => (
        <div key={i}>{line}</div>
      ))}
    </div>,
    document.body,
  )
}

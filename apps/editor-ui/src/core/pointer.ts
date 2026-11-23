// The document point under the pointer, for panels that follow it (Info).
import { useSyncExternalStore } from 'react'

type Point = { readonly x: number; readonly y: number } | null

let current: Point = null
const listeners = new Set<() => void>()

export function setPointer(p: Point): void {
  if (p === current || (p && current && p.x === current.x && p.y === current.y)) return
  current = p
  for (const l of listeners) l()
}

export function usePointer(): Point {
  return useSyncExternalStore(
    (l) => {
      listeners.add(l)
      return () => listeners.delete(l)
    },
    () => current,
  )
}

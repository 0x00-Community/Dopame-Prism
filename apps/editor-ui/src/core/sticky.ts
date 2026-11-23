import { useState, type Dispatch, type SetStateAction } from 'react'
import { store } from './store.ts'

const memory = new Map<string, unknown[]>()

export function stickySlots(dialog: string): unknown[] {
  return [...(memory.get(dialog) ?? [])]
}

export function loadSticky(dialog: string, slots: readonly unknown[]): void {
  memory.set(dialog, [...slots])
}

export function useSticky(): <T>(initial: T | (() => T)) => [T, Dispatch<SetStateAction<T>>] {
  const name = store.state.dialog ?? ''
  const slots = memory.get(name) ?? []
  memory.set(name, slots)
  let slot = 0
  return function sticky<T>(initial: T | (() => T)): [T, Dispatch<SetStateAction<T>>] {
    const k = slot++
    const [value, set] = useState<T>(() => (slots[k] !== undefined ? (slots[k] as T) : typeof initial === 'function' ? (initial as () => T)() : initial))
    slots[k] = value
    return [value, set]
  }
}

import { useState, type Dispatch, type SetStateAction } from 'react'
import { store } from '../../state/store.ts'
import { liveSlots } from '../../state/dialogMemory.ts'

export function useSticky(): <T>(initial: T | (() => T)) => [T, Dispatch<SetStateAction<T>>] {
  const slots = liveSlots(store.state.dialog ?? '')
  let slot = 0
  return function sticky<T>(initial: T | (() => T)): [T, Dispatch<SetStateAction<T>>] {
    const k = slot++
    const [value, set] = useState<T>(() => (slots[k] !== undefined ? (slots[k] as T) : typeof initial === 'function' ? (initial as () => T)() : initial))
    slots[k] = value
    return [value, set]
  }
}

import { useEffect, useState, type Dispatch, type SetStateAction } from 'react'
import { store } from '../../state/store.ts'
import { closeSession, initialSlot, openSession } from '../../state/dialogMemory.ts'

type Sticky = <T>(initial: T | (() => T)) => [T, Dispatch<SetStateAction<T>>]

function useDialogSlots(remember: boolean, id?: string): Sticky {
  const [session] = useState(() => openSession(id ?? store.state.dialog ?? '', remember))
  useEffect(() => () => closeSession(session), [session])
  let slot = 0
  return function sticky<T>(initial: T | (() => T)): [T, Dispatch<SetStateAction<T>>] {
    const k = slot++
    const [value, set] = useState<T>(() => initialSlot(session, k, typeof initial === 'function' ? (initial as () => T)() : initial))
    session.slots[k] = value
    session.setters[k] = set as (v: unknown) => void
    return [value, set]
  }
}

export function useSticky(id?: string): Sticky {
  return useDialogSlots(true, id)
}

export function useDialogValues(id?: string): Sticky {
  return useDialogSlots(false, id)
}

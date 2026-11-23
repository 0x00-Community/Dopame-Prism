import { useEffect, useRef } from 'react'
import { store } from '../../core/store.ts'

export function useEnter(run: () => void): void {
  const latest = useRef(run)
  latest.current = run
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Enter') return
      e.preventDefault()
      latest.current()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
}

// Escape runs the open dialog's Cancel when it has one, so a dialog that previews
// through history steps (Layer Style, Fade) undoes them instead of keeping them.
let dialogCancel: (() => void) | null = null

export function useCancel(run: () => void): void {
  const latest = useRef(run)
  latest.current = run
  useEffect(() => {
    const own = () => latest.current()
    dialogCancel = own
    return () => {
      if (dialogCancel === own) dialogCancel = null
    }
  }, [])
}

export function cancelDialog(): void {
  if (dialogCancel) dialogCancel()
  else store.set({ dialog: null })
}

export function close(): void {
  store.set({ dialog: null })
}

// A column of radio buttons (Photoshop's "Operation" groups).
export function Radios<T extends string>({ value, options, onChange }: { value: T; options: readonly { id: T; label: string; disabled?: boolean }[]; onChange: (v: T) => void }) {
  return (
    <div className="radios">
      {options.map((o) => (
        <span key={o.id} className={['radio', o.id === value ? 'on' : '', o.disabled ? 'disabled' : ''].join(' ')} onPointerUp={() => !o.disabled && onChange(o.id)}>
          <span className="radio-dot" />
          {o.label}
        </span>
      ))}
    </div>
  )
}

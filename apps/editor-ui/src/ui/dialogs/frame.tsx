import { useEffect, useLayoutEffect, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type ReactNode } from 'react'
import { store } from '../../state/store.ts'
import { commitDialog, hasDialogValues, loadPlace, resetDialog, savePlace, type Place } from '../../state/dialogMemory.ts'
import { dragSession } from '../widgets/drag.ts'
import { Check } from '../widgets/widgets.tsx'
import * as actions from '../../actions/index.ts'
import { holdNavigable, navGesture, spaceHeld, wheelView } from '../hooks/dialogNav.ts'

export interface FrameButton {
  readonly label?: string
  readonly run: () => void
  readonly disabled?: boolean
  readonly title?: string
}

type Run = FrameButton | (() => void)

export interface FrameButtons {
  readonly ok?: Run | null
  readonly cancel?: Run | null
  readonly more?: readonly FrameButton[]
  readonly preview?: { readonly checked: boolean; readonly onChange: (v: boolean) => void }
  readonly reset?: () => void
}

export interface DialogFrameProps {
  readonly id?: string
  readonly title: string
  readonly label?: string
  readonly buttons?: FrameButtons
  readonly className?: string
  readonly body?: string | null
  readonly layout?: 'side' | 'own'
  readonly passthrough?: boolean
  readonly alert?: boolean
  /** Enter does not press OK: for steps whose OK deletes something. */
  readonly destructive?: boolean
  readonly children?: ReactNode
}

const button = (run: Run | null | undefined, label: string): FrameButton | null =>
  !run ? null : typeof run === 'function' ? { label, run } : { ...run, label: run.label ?? label }

const cancels: Array<() => void> = []

function holdCancel(own: () => void): () => void {
  cancels.push(own)
  return () => {
    const at = cancels.lastIndexOf(own)
    if (at >= 0) cancels.splice(at, 1)
  }
}

export function useCancel(run: () => void): void {
  const latest = useRef(run)
  latest.current = run
  useEffect(() => holdCancel(() => latest.current()), [])
}

export function cancelDialog(): void {
  const top = cancels[cancels.length - 1]
  if (top) top()
  else store.set({ dialog: null })
}

export function close(): void {
  store.set({ dialog: null })
}

const frames: object[] = []
const FIELDS = [
  'input:not([disabled]):not([type=hidden]):not([type=checkbox]):not([type=radio])',
  'textarea:not([disabled])',
  'select:not([disabled])',
  '[role=checkbox][tabindex="0"]',
  '[role=radio][tabindex="0"]',
  '[role=combobox][tabindex="0"]',
].join(', ')

function inText(target: EventTarget | null): boolean {
  const el = target as HTMLElement | null
  return !!el?.closest?.('textarea, [contenteditable="true"], [contenteditable=""]')
}

function cycle(box: HTMLElement, back: boolean): void {
  const fields = [...box.querySelectorAll<HTMLElement>(FIELDS)].filter((el) => el.offsetParent !== null || el.getClientRects().length > 0)
  if (fields.length === 0) return
  const at = fields.indexOf(document.activeElement as HTMLElement)
  const next = at < 0 ? (back ? fields.length - 1 : 0) : (at + (back ? -1 : 1) + fields.length) % fields.length
  const el = fields[next]!
  if (el === document.activeElement) el.blur()
  el.focus()
  if (el instanceof HTMLInputElement || el instanceof HTMLTextAreaElement) el.select()
}

function clampPlace(p: Place, w: number, h: number): Place {
  const vw = window.innerWidth
  const vh = window.innerHeight
  return { x: Math.max(0, Math.min(p.x, vw - w)), y: Math.max(0, Math.min(p.y, vh - h)) }
}

function firstPlace(w: number, h: number, side: boolean): Place {
  if (side) return { x: window.innerWidth - w - 440, y: 120 }
  return { x: Math.round((window.innerWidth - w) / 2), y: Math.round(Math.max(48, Math.min(window.innerHeight * 0.09, (window.innerHeight - h) / 2))) }
}

function usePlacement(key: string, box: React.RefObject<HTMLDivElement | null>, side: boolean) {
  const wanted = useRef<Place | null>(loadPlace(key))
  const [at, setAt] = useState<Place | null>(null)
  useLayoutEffect(() => {
    const el = box.current
    if (!el) return
    const fit = () => {
      const r = el.getBoundingClientRect()
      wanted.current ??= firstPlace(r.width, r.height, side)
      const next = clampPlace(wanted.current, r.width, r.height)
      setAt((p) => (p && p.x === next.x && p.y === next.y ? p : next))
    }
    fit()
    const observer = typeof ResizeObserver === 'undefined' ? null : new ResizeObserver(fit)
    observer?.observe(el)
    window.addEventListener('resize', fit)
    return () => {
      observer?.disconnect()
      window.removeEventListener('resize', fit)
    }
  }, [])
  const drag = (e: React.PointerEvent) => {
    const el = box.current
    if (!el || e.button !== 0 || (e.target as HTMLElement).closest('button, input')) return
    e.preventDefault()
    const r = el.getBoundingClientRect()
    const dx = e.clientX - r.left
    const dy = e.clientY - r.top
    const move = (ev: PointerEvent) => {
      const next = clampPlace({ x: ev.clientX - dx, y: ev.clientY - dy }, r.width, r.height)
      wanted.current = next
      setAt(next)
    }
    dragSession(move, () => {
      if (wanted.current) savePlace(key, wanted.current)
    })
  }
  return { at, drag }
}

function canvasUnder(e: { clientX: number; clientY: number }): DOMRect | null {
  const box = document.querySelector<HTMLCanvasElement>('.viewport-canvas')?.getBoundingClientRect()
  if (!box || !store.doc) return null
  return e.clientX >= box.left && e.clientX < box.right && e.clientY >= box.top && e.clientY < box.bottom ? box : null
}

function useCanvasNavigation(back: React.RefObject<HTMLDivElement | null>, keys: boolean, forward: boolean): void {
  useEffect(() => (keys ? holdNavigable() : undefined), [keys])
  useEffect(() => {
    const el = back.current
    if (!forward || !el) return
    const release = holdNavigable()
    let stop: (() => void) | null = null
    const wheel = (e: WheelEvent) => {
      if (e.target !== el) return
      const box = canvasUnder(e)
      if (!box) return
      e.preventDefault()
      wheelView(e, box, store.state.prefs.wheelZoom)
    }
    const down = (e: PointerEvent) => {
      if (e.target !== el) return
      const box = canvasUnder(e)
      const kind = box ? navGesture(e, spaceHeld()) : null
      if (!box || !kind) return
      e.preventDefault()
      if (kind !== 'pan') return actions.zoomAt(kind === 'zoomIn' ? 2 : 0.5, e.clientX - box.left, e.clientY - box.top)
      let x = e.clientX
      let y = e.clientY
      el.style.cursor = 'grabbing'
      stop = dragSession(
        (ev) => {
          actions.panBy(ev.clientX - x, ev.clientY - y)
          x = ev.clientX
          y = ev.clientY
        },
        () => {
          stop = null
          el.style.cursor = ''
        },
      )
    }
    const hover = (e: PointerEvent | KeyboardEvent) => {
      if (stop) return
      const over = 'clientX' in e ? (e.target === el && !!canvasUnder(e)) : el.dataset.over === '1'
      if ('clientX' in e) el.dataset.over = over ? '1' : ''
      el.style.cursor = over && spaceHeld() ? 'grab' : ''
    }
    el.addEventListener('wheel', wheel, { passive: false })
    el.addEventListener('pointerdown', down)
    el.addEventListener('pointermove', hover)
    window.addEventListener('keydown', hover)
    window.addEventListener('keyup', hover)
    return () => {
      stop?.()
      release()
      el.removeEventListener('wheel', wheel)
      el.removeEventListener('pointerdown', down)
      el.removeEventListener('pointermove', hover)
      window.removeEventListener('keydown', hover)
      window.removeEventListener('keyup', hover)
    }
  }, [forward])
}

function useAlt(): boolean {
  const [alt, setAlt] = useState(false)
  useEffect(() => {
    const key = (e: KeyboardEvent) => setAlt(e.key === 'Alt' ? e.type === 'keydown' : e.altKey)
    const off = () => setAlt(false)
    window.addEventListener('keydown', key, true)
    window.addEventListener('keyup', key, true)
    window.addEventListener('blur', off)
    return () => {
      window.removeEventListener('keydown', key, true)
      window.removeEventListener('keyup', key, true)
      window.removeEventListener('blur', off)
    }
  }, [])
  return alt
}

export function DialogFrame({ id, title, label, buttons, className, body = 'dialog-body column', layout = 'side', passthrough, alert, destructive, children }: DialogFrameProps) {
  const [key] = useState(() => id ?? store.state.dialog ?? title)
  const box = useRef<HTMLDivElement>(null)
  const back = useRef<HTMLDivElement>(null)
  const { at, drag } = usePlacement(key, box, !!passthrough)
  useCanvasNavigation(back, !!passthrough || !!buttons?.preview, !passthrough && !!buttons?.preview)
  const alt = useAlt()
  const [me] = useState(() => ({}))
  const ok = button(buttons?.ok, 'OK')
  const cancel = button(buttons?.cancel === undefined ? close : buttons.cancel, 'Cancel')
  const runOk = () => {
    if (!ok || ok.disabled) return
    commitDialog(key)
    ok.run()
  }
  const runCancel = () => (cancel ? cancel.run() : close())
  const latest = useRef({ ok: runOk, cancel: runCancel, destructive: !!destructive })
  latest.current = { ok: runOk, cancel: runCancel, destructive: !!destructive }
  const keyed = buttons !== undefined
  useEffect(() => {
    const release = keyed ? holdCancel(() => latest.current.cancel()) : null
    frames.push(me)
    const top = () => frames[frames.length - 1] === me
    const enter = (e: KeyboardEvent) => {
      if (e.key !== 'Enter' || e.isComposing || !keyed || !top() || inText(e.target)) return
      if (store.state.picker && !box.current?.classList.contains('color-picker')) return
      if (latest.current.destructive) return
      e.preventDefault()
      setTimeout(() => latest.current.ok(), 0)
    }
    const tab = (e: KeyboardEvent) => {
      if (e.key !== 'Tab' || !top() || !box.current || e.metaKey || e.ctrlKey || e.altKey) return
      e.preventDefault()
      e.stopPropagation()
      cycle(box.current, e.shiftKey)
    }
    window.addEventListener('keydown', enter)
    window.addEventListener('keydown', tab, true)
    return () => {
      release?.()
      window.removeEventListener('keydown', enter)
      window.removeEventListener('keydown', tab, true)
      const at = frames.indexOf(me)
      if (at >= 0) frames.splice(at, 1)
    }
  }, [])
  const resettable = !!buttons?.reset || hasDialogValues(key)
  const reset = () => {
    resetDialog(key)
    buttons?.reset?.()
  }
  const showReset = alt && resettable && !!cancel
  const more = buttons?.more ?? []
  const okButton = ok ? (
    <button className="primary" disabled={ok.disabled} title={ok.title} onPointerUp={runOk}>
      {ok.label}
    </button>
  ) : null
  const cancelButton = cancel ? (
    <button disabled={!showReset && cancel.disabled} title={cancel.title} onPointerUp={showReset ? reset : cancel.run}>
      {showReset ? 'Reset' : cancel.label}
    </button>
  ) : null
  const moreButtons = more.map((b) => (
    <button key={b.label} disabled={b.disabled} title={b.title} onPointerUp={b.run}>
      {b.label}
    </button>
  ))
  const classes = ['dialog', 'dialog-frame', alert ? 'alert' : '', className ?? ''].filter(Boolean).join(' ')
  return (
    <div ref={back} className={passthrough ? 'dialog-backdrop dialog-frame-backdrop passthrough' : 'dialog-backdrop dialog-frame-backdrop'}>
      <div
        ref={box}
        className={classes}
        role={alert ? 'alertdialog' : 'dialog'}
        aria-modal="true"
        aria-label={label ?? title}
        style={at ? { left: at.x, top: at.y } : { visibility: 'hidden' }}
      >
        <div className="dialog-title" onPointerDown={drag}>
          {title}
        </div>
        {body === null ? children : <div className={body}>{children}</div>}
        {layout === 'own' ? null : alert ? (
          <div className="dialog-actions">
            {moreButtons}
            {moreButtons.length > 0 ? <span className="grow" /> : null}
            {cancelButton}
            {okButton}
          </div>
        ) : (
          <div className="dialog-actions">
            {okButton}
            {cancelButton}
            {moreButtons}
            {buttons?.preview ? <Check label="Preview" checked={buttons.preview.checked} onChange={buttons.preview.onChange} /> : null}
          </div>
        )}
      </div>
    </div>
  )
}

export function Radios<T extends string>({ value, options, onChange }: { value: T; options: readonly { id: T; label: string; disabled?: boolean }[]; onChange: (v: T) => void }) {
  const enabled = options.filter((o) => !o.disabled)
  const step = (e: ReactKeyboardEvent<HTMLSpanElement>, dir: -1 | 1) => {
    const at = enabled.findIndex((o) => o.id === value)
    const next = enabled[(at + dir + enabled.length) % enabled.length]
    if (!next) return
    onChange(next.id)
    const group = e.currentTarget.parentElement
    requestAnimationFrame(() => group?.querySelector<HTMLElement>('[role=radio][tabindex="0"]')?.focus())
  }
  return (
    <div className="radios" role="radiogroup">
      {options.map((o) => (
        <span
          key={o.id}
          role="radio"
          aria-checked={o.id === value}
          aria-disabled={o.disabled || undefined}
          tabIndex={o.id === value ? 0 : -1}
          className={['radio', o.id === value ? 'on' : '', o.disabled ? 'disabled' : ''].join(' ')}
          onPointerUp={() => !o.disabled && onChange(o.id)}
          onKeyDown={(e) => {
            if (e.metaKey || e.ctrlKey || e.altKey) return
            const dir = e.key === 'ArrowDown' || e.key === 'ArrowRight' ? 1 : e.key === 'ArrowUp' || e.key === 'ArrowLeft' ? -1 : 0
            if (dir === 0) return
            e.preventDefault()
            e.stopPropagation()
            step(e, dir)
          }}
        >
          <span className="radio-dot" />
          {o.label}
        </span>
      ))}
    </div>
  )
}

export function OutcomeLine({ text, narrowed }: { text: string; narrowed: boolean }) {
  return (
    <span className={`muted export-outcome${narrowed ? ' export-narrowed' : ''}`} data-testid="export-outcome">
      {text}
    </span>
  )
}

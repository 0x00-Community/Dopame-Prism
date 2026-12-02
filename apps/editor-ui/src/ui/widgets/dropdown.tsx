import { useContext, useEffect, useId, useLayoutEffect, useRef, useState } from 'react'
import { Icon } from './icons.tsx'
import { Popover } from './popover.tsx'
import { listKey, TypeAhead } from './menuKeys.ts'
import { FieldLabel } from './fieldLabel.ts'

export function Dropdown<T extends string>({
  value,
  options,
  onChange,
  width = 140,
  label,
}: {
  value: T
  options: readonly { id: T; label: string; group?: number }[]
  onChange: (v: T) => void
  width?: number
  label?: string
}) {
  const [open, setOpen] = useState(false)
  const [active, setActive] = useState<number | null>(null)
  const ref = useRef<HTMLDivElement>(null)
  const button = useRef<HTMLDivElement>(null)
  const list = useRef<HTMLDivElement | null>(null)
  const press = useRef<{ x: number; y: number } | null>(null)
  const pointerFocus = useRef(false)
  const typeAhead = useRef(new TypeAhead())
  const id = useId()
  const fieldLabel = useContext(FieldLabel)
  const current = options.find((o) => o.id === value)
  const at = options.findIndex((o) => o.id === value)
  let lastGroup = options[0]?.group
  const arm = (e: React.PointerEvent, always: boolean) => {
    const p = press.current
    if (p && (always || Math.hypot(e.clientX - p.x, e.clientY - p.y) > 4)) press.current = null
  }
  const show = (to: number | null) => {
    typeAhead.current.reset()
    setActive(to)
    setOpen(true)
  }
  const hide = () => {
    setOpen(false)
    setActive(null)
  }
  const choose = (i: number) => {
    const o = options[i]
    hide()
    if (pointerFocus.current) button.current?.blur()
    pointerFocus.current = false
    if (o && o.id !== value) onChange(o.id)
  }
  useEffect(() => {
    if (!open) return
    const tab = (e: KeyboardEvent) => {
      if (e.key === 'Tab') hide()
    }
    window.addEventListener('keydown', tab, true)
    return () => window.removeEventListener('keydown', tab, true)
  }, [open])
  useLayoutEffect(() => {
    const box = list.current?.parentElement
    if (!open || active === null || !box) return
    const row = box.querySelector<HTMLElement>(`[data-index="${active}"]`)
    if (!row) return
    if (row.offsetTop < box.scrollTop) box.scrollTop = row.offsetTop
    else if (row.offsetTop + row.offsetHeight > box.scrollTop + box.clientHeight) box.scrollTop = row.offsetTop + row.offsetHeight - box.clientHeight
  }, [open, active])
  const keyDown = (e: React.KeyboardEvent) => {
    const act = listKey(e, options, open, open ? active : at < 0 ? null : at, () => typeAhead.current.feed(e.key, e.timeStamp || performance.now()))
    if (act.kind === 'none') return
    e.preventDefault()
    e.stopPropagation()
    pointerFocus.current = false
    if (act.kind === 'open') show(act.to)
    else if (act.kind === 'move') setActive(act.to)
    else if (act.kind === 'choose') choose(act.at)
    else hide()
  }
  return (
    <div className="dropdown" style={{ width }} ref={ref}>
      <div
        ref={button}
        className={open ? 'dropdown-button open' : 'dropdown-button'}
        role="combobox"
        tabIndex={0}
        aria-label={label ?? fieldLabel ?? undefined}
        aria-haspopup="listbox"
        aria-expanded={open}
        aria-controls={open ? `${id}-list` : undefined}
        aria-activedescendant={open && active !== null ? `${id}-${active}` : undefined}
        onPointerDown={(e) => {
          press.current = open ? null : { x: e.clientX, y: e.clientY }
          pointerFocus.current = document.activeElement !== e.currentTarget
          if (open) hide()
          else show(at < 0 ? null : at)
        }}
        onKeyDown={keyDown}
        onBlur={() => {
          pointerFocus.current = false
        }}
      >
        <span>{current?.label ?? value}</span>
        <Icon name="chevronDown" size={12} />
      </div>
      {open ? (
        <Popover anchor={ref} onClose={hide} className="dropdown-list" minWidth={width} cues>
          <div ref={list} id={`${id}-list`} role="listbox" className="dropdown-rows" aria-label={label ?? fieldLabel ?? undefined}>
            {options.map((o, i) => {
              const separator = o.group !== lastGroup
              lastGroup = o.group
              return (
                <div key={o.id}>
                  {separator ? <div className="menu-separator" role="separator" /> : null}
                  <div
                    id={`${id}-${i}`}
                    data-index={i}
                    role="option"
                    aria-selected={o.id === value}
                    className={['dropdown-item', o.id === value ? 'selected' : '', i === active ? 'active' : ''].filter(Boolean).join(' ')}
                    onPointerDown={(e) => arm(e, true)}
                    onPointerMove={(e) => arm(e, false)}
                    onPointerEnter={() => setActive(i)}
                    onPointerUp={() => {
                      if (press.current) return
                      choose(i)
                    }}
                  >
                    {o.label}
                  </div>
                </div>
              )
            })}
          </div>
        </Popover>
      ) : null}
    </div>
  )
}

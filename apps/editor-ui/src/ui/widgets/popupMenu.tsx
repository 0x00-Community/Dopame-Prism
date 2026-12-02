import { useEffect, useId, useLayoutEffect, useRef, useState } from 'react'
import { Popover } from './popover.tsx'
import { menuKey, releaseChooses, TypeAhead, type NavEntry } from './menuKeys.ts'

export interface PopupItem {
  readonly label: string
  readonly run?: () => void
  readonly disabled?: boolean
  readonly check?: boolean
}

export type MenuEntry = PopupItem | 'separator'

export function PopupMenu({ items, x, y, close, label }: { items: readonly MenuEntry[]; x: number; y: number; close: () => void; label?: string }) {
  const [active, setActive] = useState<number | null>(null)
  const box = useRef<HTMLDivElement>(null)
  const typeAhead = useRef(new TypeAhead())
  const pressed = useRef(false)
  const id = useId()
  const choose = (item: PopupItem) => {
    if (item.disabled) return
    close()
    item.run?.()
  }
  useEffect(() => {
    const before = document.activeElement as HTMLElement | null
    const frame = requestAnimationFrame(() => box.current?.focus())
    return () => {
      cancelAnimationFrame(frame)
      const now = document.activeElement
      const lost = !now || now === document.body || !!box.current?.contains(now)
      if (lost && before && before !== document.body && before.isConnected) before.focus()
    }
  }, [])
  useLayoutEffect(() => {
    const scroller = box.current?.parentElement
    const row = active === null ? null : document.getElementById(`${id}-${active}`)
    if (!scroller || !row) return
    if (row.offsetTop < scroller.scrollTop) scroller.scrollTop = row.offsetTop
    else if (row.offsetTop + row.offsetHeight > scroller.scrollTop + scroller.clientHeight) scroller.scrollTop = row.offsetTop + row.offsetHeight - scroller.clientHeight
  }, [active])
  const keyDown = (e: React.KeyboardEvent<HTMLDivElement>) => {
    const nav: NavEntry[] = items.map((it) => (it === 'separator' ? { label: '', separator: true } : { label: it.label, disabled: it.disabled }))
    const act = menuKey(e, nav, active, false, () => typeAhead.current.feed(e.key, e.timeStamp || performance.now()))
    if (act.kind === 'none' || act.kind === 'sibling' || act.kind === 'openSub') {
      if (act.kind !== 'none') e.preventDefault()
      e.stopPropagation()
      return
    }
    e.preventDefault()
    e.stopPropagation()
    if (act.kind === 'move') setActive(act.to)
    else if (act.kind === 'activate') {
      const item = items[act.at]
      if (item && item !== 'separator') choose(item)
    } else close()
  }
  return (
    <Popover anchor={{ x, y }} onClose={close} className="menu-list context-menu" gap={0} cues>
      <div
        ref={box}
        role="menu"
        tabIndex={-1}
        aria-label={label}
        aria-activedescendant={active !== null ? `${id}-${active}` : undefined}
        className="popup-rows"
        onKeyDown={keyDown}
        onPointerDown={() => {
          pressed.current = true
        }}
      >
        {items.map((item, i) =>
          item === 'separator' ? (
            <div key={i} className="menu-separator" role="separator" />
          ) : (
            <div
              key={item.label}
              id={`${id}-${i}`}
              role={item.check !== undefined ? 'menuitemcheckbox' : 'menuitem'}
              aria-checked={item.check !== undefined ? !!item.check : undefined}
              aria-disabled={item.disabled || undefined}
              className={[item.disabled ? 'menu-item disabled' : 'menu-item', i === active ? 'active' : ''].filter(Boolean).join(' ')}
              onPointerEnter={() => setActive(i)}
              onPointerUp={(e) => {
                if (releaseChooses(pressed.current, { x, y }, { x: e.clientX, y: e.clientY })) choose(item)
              }}
            >
              <span className="menu-check" aria-hidden="true">{item.check ? '✓' : ''}</span>
              <span className="menu-label">{item.label}</span>
            </div>
          ),
        )}
      </div>
    </Popover>
  )
}

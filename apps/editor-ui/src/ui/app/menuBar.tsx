import { useEffect, useRef, useState } from 'react'
import { store, useApp } from '../../state/store.ts'
import { menus, PANEL_MENUS, type MenuEntry } from './menus.ts'

function MenuList({ items, sub }: { items: readonly MenuEntry[]; sub?: boolean }) {
  const [hover, setHover] = useState<string | null>(null)
  const pending = useRef<ReturnType<typeof setTimeout> | null>(null)
  useEffect(() => () => {
    if (pending.current) clearTimeout(pending.current)
  }, [])
  const enter = (label: string) => {
    if (pending.current) clearTimeout(pending.current)
    pending.current = null
    if (label === hover) return
    const openSub = items.some((it) => it !== 'separator' && it.label === hover && it.items)
    if (!openSub) return setHover(label)
    pending.current = setTimeout(() => setHover(label), 250)
  }
  return (
    <div className={sub ? 'menu-list submenu' : 'menu-list'} role="menu">
      {items.map((item, i) =>
        item === 'separator' ? (
          <div key={i} className="menu-separator" role="separator" />
        ) : (
          <div
            key={item.label}
            role={item.check !== undefined ? 'menuitemcheckbox' : 'menuitem'}
            aria-label={item.label}
            aria-checked={item.check !== undefined ? !!item.check : undefined}
            aria-disabled={item.disabled || undefined}
            aria-haspopup={item.items ? 'menu' : undefined}
            aria-expanded={item.items ? hover === item.label : undefined}
            aria-keyshortcuts={item.keys}
            className={[item.disabled ? 'menu-item disabled' : 'menu-item', item.items && hover === item.label ? 'open' : ''].join(' ')}
            onPointerEnter={() => enter(item.label)}
            onPointerUp={() => {
              if (item.disabled || item.items) return
              store.set({ menu: null })
              item.run?.()
            }}
          >
            <span className="menu-check" aria-hidden="true">{item.check ? '✓' : ''}</span>
            <span className="menu-label">{item.label}</span>
            <span className="menu-keys" aria-hidden="true">{item.items ? '▸' : (item.keys ?? '')}</span>
            {item.items && !item.disabled && hover === item.label ? <MenuList items={item.items} sub /> : null}
          </div>
        ),
      )}
    </div>
  )
}

export function MenuBar() {
  const open = useApp((s) => s.menu)
  useApp((s) => s.docs)
  useApp((s) => s.hud)
  useApp((s) => s.panels)
  return (
    <nav className="menubar" role="menubar" aria-label="Main menu">
      <span className="app-mark" aria-hidden="true">Dp</span>
      {menus().filter(([title]) => title !== PANEL_MENUS).map(([title, items]) => (
        <div key={title} className="menu-root">
          <span
            role="menuitem"
            aria-haspopup="menu"
            aria-expanded={open === title}
            className={open === title ? 'menu-title open' : 'menu-title'}
            onPointerDown={() => store.set({ menu: open === title ? null : title })}
            onPointerEnter={() => open && open !== title && store.set({ menu: title })}
          >
            {title}
          </span>
          {open === title ? <MenuList items={items} /> : null}
        </div>
      ))}
      <span className="grow" />
      <span className="menubar-right muted">{useApp((s) => (s.backend ? `${s.backend.runtime} · worker ${s.backend.worker}` : ''))}</span>
    </nav>
  )
}

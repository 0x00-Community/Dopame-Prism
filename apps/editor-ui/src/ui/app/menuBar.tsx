import { useEffect, useLayoutEffect, useRef, useState } from 'react'
import { store, useApp } from '../../state/store.ts'
import { placePopup, ScrollCue, useScrollCues, type PopupPlace } from '../widgets/popover.tsx'
import { menus, PANEL_MENUS, type MenuEntry } from './menus.ts'
import { barKey, edge, menuKey, printable, TypeAhead, type NavEntry } from '../widgets/menuKeys.ts'

const SUBMENU_INSET = 5
const MENU_GAP = 2

function useMenuPlace(sub: boolean) {
  const ref = useRef<HTMLDivElement>(null)
  const [pos, setPos] = useState<PopupPlace | null>(null)
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    const update = () => {
      const r = el.parentElement?.getBoundingClientRect()
      if (!r) return
      const next = sub
        ? placePopup(new DOMRect(r.x, r.y - SUBMENU_INSET, r.width, r.height), el.offsetWidth, el.scrollHeight, 'right', 'start', 0)
        : placePopup(r, el.offsetWidth, el.scrollHeight, 'below', 'start', MENU_GAP, true)
      setPos((p) => (p && p.left === next.left && p.top === next.top && p.maxHeight === next.maxHeight ? p : next))
    }
    update()
    const watch = new ResizeObserver(update)
    watch.observe(el)
    window.addEventListener('resize', update)
    window.addEventListener('scroll', update, true)
    return () => {
      watch.disconnect()
      window.removeEventListener('resize', update)
      window.removeEventListener('scroll', update, true)
    }
  }, [sub])
  return { ref, ready: pos !== null, style: pos ? { left: pos.left, top: pos.top, maxHeight: pos.maxHeight } : { left: 0, top: 0, visibility: 'hidden' as const } }
}

type FocusRequest = { readonly edge: 'first' | 'last'; readonly seq: number }

let returnTo: HTMLElement | null = null

const toNav = (items: readonly MenuEntry[]): NavEntry[] =>
  items.map((it) => (it === 'separator' ? { label: '', separator: true } : { label: it.label, disabled: it.disabled, submenu: !!it.items }))

function rowsOf(list: HTMLElement | null): HTMLElement[] {
  if (!list) return []
  return [...list.children].filter((c): c is HTMLElement => c instanceof HTMLElement && c.dataset.index !== undefined)
}

function titles(): HTMLElement[] {
  return [...document.querySelectorAll<HTMLElement>('.menubar .menu-title')]
}

export function focusMenuBar(): boolean {
  const first = titles()[0]
  if (!first) return false
  const now = document.activeElement as HTMLElement | null
  if (!now?.closest('.menubar')) returnTo = now && now !== document.body ? now : null
  store.set({ menu: null })
  first.focus()
  return true
}

function leaveMenuBar(): void {
  const back = returnTo
  returnTo = null
  const now = document.activeElement as HTMLElement | null
  if (!now?.closest('.menubar')) return
  if (back?.isConnected) back.focus()
  else now.blur()
}

function leaveAfterRun(): void {
  requestAnimationFrame(() => {
    const now = document.activeElement as HTMLElement | null
    if (!now || now === document.body || now.closest('.menubar')) leaveMenuBar()
  })
}

function MenuList({
  items,
  sub,
  focus,
  onSibling,
  onCloseSub,
}: {
  items: readonly MenuEntry[]
  sub?: boolean
  focus?: FocusRequest | null
  onSibling?: (dir: -1 | 1) => void
  onCloseSub?: () => void
}) {
  const [hover, setHover] = useState<string | null>(null)
  const [active, setActive] = useState<number | null>(null)
  const [subFocus, setSubFocus] = useState<FocusRequest | null>(null)
  const pending = useRef<ReturnType<typeof setTimeout> | null>(null)
  const typeAhead = useRef(new TypeAhead())
  const place = useMenuPlace(!!sub)
  const cues = useScrollCues(place.ref)
  useEffect(() => () => {
    if (pending.current) clearTimeout(pending.current)
  }, [])
  const focusRow = (i: number) => {
    setActive(i)
    rowsOf(place.ref.current).find((r) => r.dataset.index === String(i))?.focus()
  }
  const served = useRef(0)
  useLayoutEffect(() => {
    if (!focus || !place.ready || served.current === focus.seq) return
    served.current = focus.seq
    const nav = toNav(items)
    const i = edge(nav, focus.edge)
    if (i !== null) focusRow(i)
    else place.ref.current?.focus()
  }, [focus?.seq, place.ready])
  const enter = (label: string, i: number) => {
    setActive(i)
    if (pending.current) clearTimeout(pending.current)
    pending.current = null
    if (label === hover) return
    const openSub = items.some((it) => it !== 'separator' && it.label === hover && it.items)
    if (!openSub) return setHover(label)
    pending.current = setTimeout(() => setHover(label), 250)
  }
  const runItem = (item: Exclude<MenuEntry, 'separator'>) => {
    if (item.disabled || item.items) return
    store.set({ menu: null })
    item.run?.()
    leaveAfterRun()
  }
  const keyDown = (e: React.KeyboardEvent<HTMLDivElement>) => {
    if ((e.target as HTMLElement).closest('[role=menu]') !== place.ref.current) return
    const nav = toNav(items)
    const act = menuKey(e, nav, active, !!sub, () => typeAhead.current.feed(e.key, e.timeStamp || performance.now()))
    if (act.kind === 'none') {
      if (printable(e)) {
        e.preventDefault()
        e.stopPropagation()
      }
      return
    }
    e.preventDefault()
    e.stopPropagation()
    if (act.kind === 'move') {
      if (pending.current) clearTimeout(pending.current)
      setHover(null)
      focusRow(act.to)
    } else if (act.kind === 'activate') {
      const item = items[act.at]
      if (item && item !== 'separator') runItem(item)
    } else if (act.kind === 'openSub') {
      const item = items[act.at]
      if (!item || item === 'separator') return
      setHover(item.label)
      setSubFocus((f) => ({ edge: 'first', seq: (f?.seq ?? 0) + 1 }))
    } else if (act.kind === 'closeSub') onCloseSub?.()
    else if (act.kind === 'sibling') onSibling?.(act.dir)
    else if (act.kind === 'close') {
      const title = place.ref.current?.parentElement?.firstElementChild as HTMLElement | null | undefined
      store.set({ menu: null })
      title?.focus()
    } else if (act.kind === 'tab') {
      store.set({ menu: null })
      leaveMenuBar()
    }
  }
  return (
    <div ref={place.ref} className={sub ? 'menu-list submenu' : 'menu-list'} role="menu" tabIndex={-1} style={place.style} onKeyDown={keyDown}>
      <ScrollCue side="up" cues={cues} />
      {items.map((item, i) =>
        item === 'separator' ? (
          <div key={i} className="menu-separator" role="separator" />
        ) : (
          <div
            key={item.label}
            data-index={i}
            tabIndex={-1}
            role={item.check !== undefined ? 'menuitemcheckbox' : 'menuitem'}
            aria-label={item.label}
            aria-checked={item.check !== undefined ? !!item.check : undefined}
            aria-disabled={item.disabled || undefined}
            aria-haspopup={item.items ? 'menu' : undefined}
            aria-expanded={item.items ? hover === item.label : undefined}
            aria-keyshortcuts={item.keys}
            className={[item.disabled ? 'menu-item disabled' : 'menu-item', item.items && hover === item.label ? 'open' : '', active === i ? 'active' : ''].join(' ')}
            onPointerEnter={() => enter(item.label, i)}
            onPointerUp={() => runItem(item)}
          >
            <span className="menu-check" aria-hidden="true">{item.check ? '✓' : ''}</span>
            <span className="menu-label">{item.label}</span>
            <span className="menu-keys" aria-hidden="true">{item.items ? '▸' : (item.keys ?? '')}</span>
            {item.items && !item.disabled && hover === item.label ? (
              <MenuList
                items={item.items}
                sub
                focus={subFocus}
                onSibling={onSibling}
                onCloseSub={() => {
                  setHover(null)
                  setSubFocus(null)
                  focusRow(i)
                }}
              />
            ) : null}
          </div>
        ),
      )}
      <ScrollCue side="down" cues={cues} />
    </div>
  )
}

export function MenuBar() {
  const open = useApp((s) => s.menu)
  const [focus, setFocus] = useState<FocusRequest | null>(null)
  useApp((s) => s.docs)
  useApp((s) => s.hud)
  useApp((s) => s.panels)
  const list = menus().filter(([title]) => title !== PANEL_MENUS)
  const names = list.map(([title]) => title)
  const openAt = (title: string, edgeOf: 'first' | 'last') => {
    store.set({ menu: title })
    setFocus((f) => ({ edge: edgeOf, seq: (f?.seq ?? 0) + 1 }))
  }
  const sibling = (dir: -1 | 1) => {
    if (!open) return
    const at = names.indexOf(open)
    const next = names[(at + dir + names.length) % names.length]
    if (!next) return
    titles()[names.indexOf(next)]?.focus()
    openAt(next, 'first')
  }
  const titleKey = (e: React.KeyboardEvent<HTMLSpanElement>, title: string) => {
    if (e.target !== e.currentTarget) return
    const at = names.indexOf(title)
    const act = barKey(e, names.length, at, open === title)
    if (act.kind === 'none') return
    e.preventDefault()
    e.stopPropagation()
    if (act.kind === 'focus') {
      titles()[act.to]?.focus()
      const next = names[act.to]
      setFocus(null)
      if (open && next) store.set({ menu: next })
    } else if (act.kind === 'open') openAt(title, act.item)
    else if (act.kind === 'close') store.set({ menu: null })
    else {
      store.set({ menu: null })
      leaveMenuBar()
    }
  }
  return (
    <nav className="menubar" role="menubar" aria-label="Main menu">
      <span className="app-mark" aria-hidden="true">Dp</span>
      {list.map(([title, items]) => (
        <div key={title} className="menu-root">
          <span
            role="menuitem"
            tabIndex={-1}
            aria-haspopup="menu"
            aria-expanded={open === title}
            className={open === title ? 'menu-title open' : 'menu-title'}
            onPointerDown={(e) => {
              const now = document.activeElement as HTMLElement | null
              if (!now?.closest('.menubar')) returnTo = now && now !== document.body ? now : null
              setFocus(null)
              if (open === title) {
                store.set({ menu: null })
                leaveMenuBar()
                return
              }
              e.currentTarget.focus()
              store.set({ menu: title })
            }}
            onPointerEnter={() => {
              if (!open || open === title) return
              setFocus(null)
              store.set({ menu: title })
            }}
            onKeyDown={(e) => titleKey(e, title)}
          >
            {title}
          </span>
          {open === title ? <MenuList items={items} focus={focus} onSibling={sibling} /> : null}
        </div>
      ))}
      <span className="grow" />
      <span className="menubar-right muted">{useApp((s) => (s.backend ? `${s.backend.runtime} · worker ${s.backend.worker}` : ''))}</span>
    </nav>
  )
}

import { useEffect, useRef, useState, type ReactNode } from 'react'
import { store, useApp } from '../../state/store.ts'
import { persisted } from '../../platform/storage.ts'
import { dragSession } from './drag.ts'
import { PopupMenu, type MenuEntry } from './popupMenu.tsx'
import { Icon } from './icons.tsx'

const FOLD_KEY = 'dopame.panels.folded'

const foldStore = persisted<Record<string, boolean>>(FOLD_KEY, (v) => v as Record<string, boolean>, () => ({}))
const folded = foldStore.load()
const foldListeners = new Set<() => void>()

function setFolded(id: string, value: boolean): void {
  folded[id] = value
  for (const f of foldListeners) f()
  foldStore.save(folded)
}

function useFolded(id: string): boolean {
  const [, bump] = useState(0)
  useEffect(() => {
    const f = () => bump((n) => n + 1)
    foldListeners.add(f)
    return () => {
      foldListeners.delete(f)
    }
  }, [])
  return !!folded[id]
}

const SIZE_KEY = 'dopame.panels.size'

const sizeStore = persisted<Record<string, number>>(SIZE_KEY, (v) => v as Record<string, number>, () => ({}))
const sizes = sizeStore.load()

function saveSizes(): void {
  sizeStore.save(sizes)
}

const PANEL_KEYS: Readonly<Record<string, string>> = { brushSettings: 'brush' }

export function Panel({
  id,
  tabs,
  pages,
  grow,
  menu,
}: {
  id: string
  tabs: readonly string[]
  pages: readonly ReactNode[]
  grow?: boolean
  menu?: readonly MenuEntry[]
}) {
  const active = useApp((s) => Math.min(s.tabs[id] ?? 0, tabs.length - 1))
  const collapsed = useFolded(id)
  const [menuAt, setMenuAt] = useState<{ x: number; y: number } | null>(null)
  const [stored, setHeight] = useState<number | undefined>(sizes[id])
  const height = grow ? stored : undefined
  const section = useRef<HTMLElement>(null)
  const page = pages[active]
  const resize = (e: React.PointerEvent) => {
    if (e.button !== 0 || !section.current) return
    e.preventDefault()
    const y0 = e.clientY
    const h0 = section.current.getBoundingClientRect().height
    dragSession(
      (ev) => setHeight(Math.round(Math.min(window.innerHeight * 0.8, Math.max(60, h0 + ev.clientY - y0)))),
      () =>
        setHeight((h) => {
          if (h !== undefined) sizes[id] = h
          saveSizes()
          return h
        }),
    )
  }
  const resetSize = () => {
    delete sizes[id]
    saveSizes()
    setHeight(undefined)
  }
  const toggle = () => setFolded(id, !collapsed)
  const close = () => store.set((s) => ({ panels: { ...s.panels, [PANEL_KEYS[id] ?? id]: false } }))
  const items: MenuEntry[] = [
    ...(menu && menu.length > 0 ? [...menu, 'separator' as const] : []),
    { label: collapsed ? 'Expand Panel' : 'Collapse Panel', run: toggle },
    { label: 'Close', run: close },
  ]
  return (
    <section
      ref={section}
      className={(grow ? 'panel grow' : 'panel') + (collapsed ? ' collapsed' : '') + (height && !collapsed ? ' sized' : '')}
      style={height && !collapsed ? { height } : undefined}
      data-panel={id}
      data-tab={tabs[active]}
      role="region"
      aria-label={tabs[active]}
    >
      <header className="panel-tabs" role="tablist" aria-label={`${tabs.join(', ')} panel`} onDoubleClick={(e) => e.target === e.currentTarget && toggle()}>
        {tabs.map((t, i) => (
          <span
            key={t}
            role="tab"
            aria-selected={i === active}
            className={i === active ? 'panel-tab active' : 'panel-tab'}
            onPointerDown={() => {
              store.set((s) => ({ tabs: { ...s.tabs, [id]: i } }))
              if (collapsed) setFolded(id, false)
            }}
            onDoubleClick={toggle}
          >
            {t}
          </span>
        ))}
        <span
          className="panel-fold"
          role="button"
          aria-label={collapsed ? 'Expand panel' : 'Collapse panel'}
          aria-expanded={!collapsed}
          title={collapsed ? 'Expand panel' : 'Collapse panel'}
          onPointerDown={(e) => e.stopPropagation()}
          onClick={toggle}
        >
          <Icon name={collapsed ? 'chevronDown' : 'chevronUp'} size={12} />
        </span>
        <span
          className="panel-menu"
          role="button"
          aria-label="Panel menu"
          aria-haspopup="menu"
          title="Panel menu"
          onPointerDown={(e) => {
            e.stopPropagation()
            const r = e.currentTarget.getBoundingClientRect()
            setMenuAt({ x: r.right - 200, y: r.bottom + 2 })
          }}
        >
          <Icon name="ellipsis" size={14} />
        </span>
      </header>
      {collapsed ? null : <div className="panel-body" role="tabpanel" aria-label={tabs[active]}>{page ?? <div className="empty">{tabs[active]}: not available yet</div>}</div>}
      {collapsed || !grow ? null : <div className="panel-resize" title="Drag to resize; double-click to reset" onPointerDown={resize} onDoubleClick={resetSize} />}
      {menuAt ? <PopupMenu items={items} x={menuAt.x} y={menuAt.y} close={() => setMenuAt(null)} /> : null}
    </section>
  )
}
export function Section({ id, title, children }: { id: string; title: string; children: ReactNode }) {
  const collapsed = useFolded(id)
  return (
    <div className={collapsed ? 'section collapsed' : 'section'}>
      <div className="section-head" onPointerDown={() => setFolded(id, !collapsed)}>
        <Icon name={collapsed ? 'chevronRight' : 'chevronDown'} size={11} />
        <span>{title}</span>
      </div>
      {collapsed ? null : <div className="section-body">{children}</div>}
    </div>
  )
}

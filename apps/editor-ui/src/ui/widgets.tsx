import { createContext, useCallback, useContext, useEffect, useRef, useState, type ReactNode } from 'react'
import { store, useApp } from '../core/store.ts'
import { dragSession } from './drag.ts'
import { PopupMenu, useEscape, type MenuEntry } from './panels/menu.tsx'

const GLYPHS = {
  move: 0xe121,
  marquee: 0xe1cb,
  eyedropper: 0xe13b,
  brush: 0xe1d3,
  sunDim: 0xe299,
  flame: 0xe0d2,
  droplet: 0xe0b4,
  eraser: 0xe28f,
  bucket: 0xe2e6,
  gradient: 0xe3b6,
  search: 0xe151,
  check: 0xe06c,
  hand: 0xe1d7,
  zoom: 0xe1b6,
  zoomOut: 0xe1b7,
  eye: 0xe0ba,
  eyeOff: 0xe0bb,
  plus: 0xe13d,
  bandage: 0xe61d,
  patch: 0xe509,
  contentAwareMove: 0xe1c4,
  pencil: 0xe1f9,
  patternStamp: 0xe4ff,
  polygonShape: 0xe0f3,
  lineShape: 0xe51d,
  colorReplace: 0xe3db,
  redEye: 0xe536,
  minus: 0xe11c,
  chevronUp: 0xe070,
  trash: 0xe18e,
  folder: 0xe0d7,
  history: 0xe1f5,
  undo: 0xe2a1,
  redo: 0xe2a0,
  lock: 0xe10b,
  link: 0xe102,
  chevronDown: 0xe06d,
  chevronRight: 0xe06f,
  play: 0xe13c,
  stop: 0xe167,
  record: 0xe076,
  swap: 0xe24a,
  x: 0xe1b2,
  copy: 0xe09e,
  image: 0xe0f6,
  filePlus: 0xe0c9,
  fx: 0xe22d,
  mask: 0xe173,
  adjust: 0xe09d,
  group: 0xe0d9,
  layers: 0xe529,
  sliders: 0xe29a,
  palette: 0xe1dd,
  merge: 0xe43f,
  info: 0xe0f9,
  ellipsis: 0xe0b6,
  crop: 0xe0ab,
  lasso: 0xe1ce,
  rowMarquee: 0xe1c8,
  columnMarquee: 0xe1c9,
  freeformPen: 0xe130,
  magnet: 0xe2b5,
  alignLeft: 0xe185,
  alignCenter: 0xe182,
  alignRight: 0xe183,
  alignJustify: 0xe184,
  ellipse: 0xe4b0,
  rectShape: 0xe376,
  roundRectShape: 0xe648,
  ellipseShape: 0xe076,
  polygon: 0xe52b,
  wand: 0xe357,
  selNew: 0xe167,
  selAdd: 0xe65a,
  selSubtract: 0xe659,
  selIntersect: 0xe658,
  type: 0xe198,
  pen: 0xe131,
  pathSelect: 0xe1c3,
  directSelect: 0xe11f,
  stamp: 0xe3bb,
  sparkles: 0xe412,
  triangle: 0xe192,
  pointer: 0xe1e8,
  quickSel: 0xe2e8,
  ruler: 0xe14b,
  sampler: 0xe0ac,
  blend: 0xe59c,
  rotateCw: 0xe149,
  rotateCcw: 0xe148,
  shrink: 0xe220,
  expand: 0xe21a,
  camera: 0xe064,
} as const

export type IconName = keyof typeof GLYPHS

export function Icon({ name, size }: { name: IconName; size?: number }) {
  return (
    <i className="icon" style={size ? { fontSize: size } : undefined}>
      {String.fromCodePoint(GLYPHS[name])}
    </i>
  )
}

type Scrub = {
  readonly value: number
  readonly min: number
  readonly max: number
  readonly step: number
  readonly onChange: (v: number) => void
  readonly onCommit?: ((v: number) => void) | undefined
}

const ScrubContext = createContext<((s: Scrub | null) => void) | null>(null)

function scrubDrag(e: React.PointerEvent, s: Scrub, moved: { current: boolean }): void {
  const x0 = e.clientX
  const range = s.max - s.min
  const unit = Math.max(s.step, Math.round(range / 400 / s.step) * s.step)
  let last = s.value
  moved.current = false
  dragSession(
    (ev) => {
      const dx = ev.clientX - x0
      if (!moved.current && Math.abs(dx) < 3) return
      moved.current = true
      const k = ev.shiftKey ? 10 : ev.altKey ? 0.1 : 1
      const raw = s.value + dx * unit * k
      const v = Math.min(s.max, Math.max(s.min, Number((Math.round(raw / s.step) * s.step).toFixed(6))))
      if (v === last) return
      last = v
      s.onChange(v)
    },
    () => {
      if (moved.current) s.onCommit?.(last)
    },
  )
}

export function fieldKeys(e: React.KeyboardEvent): void {
  if (e.key !== 'Enter' && e.key !== 'Escape') e.stopPropagation()
}

export function Slider({
  value,
  min,
  max,
  step = 1,
  format,
  onChange,
  onCommit,
  width = 120,
}: {
  value: number
  min: number
  max: number
  step?: number
  format?: (v: number) => string
  onChange: (v: number) => void
  onCommit?: (v: number) => void
  width?: number
}) {
  const track = useRef<HTMLDivElement>(null)
  const drag = useRef<(() => void) | null>(null)
  useEffect(() => () => drag.current?.(), [])
  const register = useContext(ScrubContext)
  useEffect(() => {
    register?.({ value, min, max, step, onChange, onCommit })
  })
  useEffect(() => () => register?.(null), [register])
  const latest = useRef(value)
  latest.current = value
  const [draft, setDraftState] = useState<string | null>(null)
  const draftRef = useRef<string | null>(null)
  const setDraft = (d: string | null) => {
    draftRef.current = d
    setDraftState(d)
  }
  const t = Math.min(1, Math.max(0, (value - min) / (max - min)))
  const snap = (raw: number) => {
    const v = Math.round(raw / step) * step
    return Math.min(max, Math.max(min, Number(v.toFixed(6))))
  }
  const set = (clientX: number) => {
    const el = track.current
    if (!el) return
    const box = el.getBoundingClientRect()
    const ratio = Math.min(1, Math.max(0, (clientX - box.left) / box.width))
    const v = snap(min + ratio * (max - min))
    latest.current = v
    onChange(v)
  }
  const shown = format?.(value) ?? ''
  const parts = /^\s*([-+]?\d[\d.,]*)\s*(.*)$/.exec(shown)
  const number = parts?.[1] ?? null
  const unit = parts ? parts[2]! : shown
  const commitDraft = () => {
    const text = draftRef.current
    if (text === null) return
    const parsed = Number.parseFloat(text.replace(',', '.'))
    setDraft(null)
    if (!Number.isFinite(parsed)) return
    const v = snap(parsed)
    latest.current = v
    onChange(v)
    onCommit?.(v)
  }
  return (
    <div className="slider-wrap" style={{ width }}>
      <div
        className="slider"
        ref={track}
        onPointerDown={(e) => {
          set(e.clientX)
          drag.current?.()
          drag.current = dragSession(
            (ev) => set(ev.clientX),
            () => {
              drag.current = null
              onCommit?.(latest.current)
            },
          )
        }}
      >
        <div className="slider-rail">
          <div className="slider-fill" style={{ width: `${t * 100}%` }} />
        </div>
        <div className="slider-thumb" style={{ left: `${t * 100}%` }} />
      </div>
      {number !== null ? (
        <input
          className="slider-number"
          value={draft ?? number}
          onChange={(e) => setDraft(e.target.value)}
          onFocus={(e) => e.currentTarget.select()}
          onBlur={commitDraft}
          onKeyDown={(e) => {
            if (e.key === 'Enter') {
              commitDraft()
              e.currentTarget.blur()
              return
            }
            if (e.key === 'Escape') {
              const editing = draftRef.current !== null
              setDraft(null)
              e.currentTarget.blur()
              if (editing) e.stopPropagation()
              return
            }
            e.stopPropagation()
            if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
              e.preventDefault()
              const v = snap(latest.current + (e.key === 'ArrowUp' ? 1 : -1) * step * (e.shiftKey ? 10 : 1))
              latest.current = v
              setDraft(null)
              onChange(v)
              onCommit?.(v)
            }
          }}
        />
      ) : null}
      {number !== null || unit ? <span className="slider-unit">{unit}</span> : null}
    </div>
  )
}

export function PopSlider({
  label,
  value,
  min,
  max,
  step = 1,
  unit = '%',
  onChange,
  onCommit,
}: {
  label: string
  value: number
  min: number
  max: number
  step?: number
  unit?: string
  onChange: (v: number) => void
  onCommit: (v: number) => void
}) {
  const [open, setOpen] = useState(false)
  const [draft, setDraft] = useState<string | null>(null)
  const [focused, setFocused] = useState(false)
  const ref = useRef<HTMLSpanElement>(null)
  const moved = useRef(false)
  useEffect(() => setDraft(null), [value])
  useEffect(() => {
    if (!open) return
    const close = (e: PointerEvent) => {
      if (ref.current && !ref.current.contains(e.target as Node)) setOpen(false)
    }
    window.addEventListener('pointerdown', close)
    return () => window.removeEventListener('pointerdown', close)
  }, [open])
  useEscape(() => setOpen(false), open)
  const clamp = (v: number) => Math.min(max, Math.max(min, Math.round(v / step) * step))
  const commitText = (text: string) => {
    setDraft(null)
    const parsed = Number.parseFloat(text.replace(',', '.'))
    if (!Number.isFinite(parsed)) return
    const v = clamp(parsed)
    onChange(v)
    onCommit(v)
  }
  return (
    <span className="pop-slider" ref={ref}>
      <span
        className="field-label scrub"
        title="Drag left or right to change the value (Shift: faster, Option: finer)"
        onPointerDown={(e) => {
          if (e.button !== 0) return
          e.preventDefault()
          scrubDrag(e, { value, min, max, step, onChange, onCommit }, moved)
        }}
      >
        {label}
      </span>
      <span className="pop-slider-box">
        <input
          value={focused && draft !== null ? draft : `${value}${unit}`}
          onFocus={(e) => {
            setFocused(true)
            e.currentTarget.select()
          }}
          onChange={(e) => setDraft(e.target.value)}
          onBlur={(e) => {
            setFocused(false)
            if (draft !== null) commitText(e.currentTarget.value)
          }}
          onKeyDown={(e) => {
            e.stopPropagation()
            if (e.key === 'Enter') {
              commitText(e.currentTarget.value)
              e.currentTarget.blur()
            } else if (e.key === 'Escape') {
              setDraft(null)
              e.currentTarget.blur()
            } else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
              e.preventDefault()
              const v = clamp(value + (e.key === 'ArrowUp' ? 1 : -1) * step * (e.shiftKey ? 10 : 1))
              setDraft(null)
              onChange(v)
            }
          }}
          onKeyUp={(e) => {
            if (e.key === 'ArrowUp' || e.key === 'ArrowDown') onCommit(value)
          }}
        />
        <span
          className={open ? 'pop-slider-toggle open' : 'pop-slider-toggle'}
          onPointerDown={(e) => {
            e.preventDefault()
            setOpen(!open)
          }}
        >
          <Icon name="chevronDown" size={10} />
        </span>
      </span>
      {open ? (
        <span className="pop-slider-pop">
          <Slider value={value} min={min} max={max} step={step} onChange={onChange} onCommit={onCommit} width={150} />
        </span>
      ) : null}
    </span>
  )
}

export function Field({ label, children }: { label: string; children: ReactNode }) {
  const scrub = useRef<Scrub | null>(null)
  const moved = useRef(false)
  const [scrubbable, setScrubbable] = useState(false)
  const register = useCallback((s: Scrub | null) => {
    scrub.current = s
    setScrubbable(s !== null)
  }, [])
  return (
    <ScrubContext.Provider value={register}>
      <div className="field">
        <span
          className={scrubbable ? 'field-label scrub' : 'field-label'}
          title={scrubbable ? 'Drag left or right to change the value (Shift: faster, Option: finer)' : undefined}
          onPointerDown={(e) => {
            if (!scrub.current || e.button !== 0) return
            e.preventDefault()
            scrubDrag(e, scrub.current, moved)
          }}
        >
          {label}
        </span>
        {children}
      </div>
    </ScrubContext.Provider>
  )
}

export function Dropdown<T extends string>({
  value,
  options,
  onChange,
  width = 140,
}: {
  value: T
  options: readonly { id: T; label: string; group?: number }[]
  onChange: (v: T) => void
  width?: number
}) {
  const [open, setOpen] = useState(false)
  const ref = useRef<HTMLDivElement>(null)
  useEffect(() => {
    if (!open) return
    const close = (e: PointerEvent) => {
      if (ref.current && !ref.current.contains(e.target as Node)) setOpen(false)
    }
    window.addEventListener('pointerdown', close)
    return () => window.removeEventListener('pointerdown', close)
  }, [open])
  useEscape(() => setOpen(false), open)
  const current = options.find((o) => o.id === value)
  let lastGroup = options[0]?.group
  return (
    <div className="dropdown" style={{ width }} ref={ref}>
      <div className={open ? 'dropdown-button open' : 'dropdown-button'} onPointerDown={() => setOpen(!open)}>
        <span>{current?.label ?? value}</span>
        <Icon name="chevronDown" size={12} />
      </div>
      {open ? (
        <div className="dropdown-list">
          {options.map((o) => {
            const separator = o.group !== lastGroup
            lastGroup = o.group
            return (
              <div key={o.id}>
                {separator ? <div className="menu-separator" /> : null}
                <div
                  className={o.id === value ? 'dropdown-item selected' : 'dropdown-item'}
                  onPointerUp={() => {
                    setOpen(false)
                    onChange(o.id)
                  }}
                >
                  {o.label}
                </div>
              </div>
            )
          })}
        </div>
      ) : null}
    </div>
  )
}

const FOLD_KEY = 'dopame.panels.folded'

function loadFolded(): Record<string, boolean> {
  try {
    return JSON.parse(globalThis.localStorage?.getItem(FOLD_KEY) ?? '{}') as Record<string, boolean>
  } catch {
    return {}
  }
}

const folded = loadFolded()
const foldListeners = new Set<() => void>()

function setFolded(id: string, value: boolean): void {
  folded[id] = value
  for (const f of foldListeners) f()
  try {
    globalThis.localStorage?.setItem(FOLD_KEY, JSON.stringify(folded))
  } catch {
    return
  }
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

function loadSizes(): Record<string, number> {
  try {
    return JSON.parse(globalThis.localStorage?.getItem(SIZE_KEY) ?? '{}') as Record<string, number>
  } catch {
    return {}
  }
}

const sizes = loadSizes()

function saveSizes(): void {
  try {
    globalThis.localStorage?.setItem(SIZE_KEY, JSON.stringify(sizes))
  } catch {
    return
  }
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
  const [height, setHeight] = useState<number | undefined>(sizes[id])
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
    >
      <header className="panel-tabs" onDoubleClick={(e) => e.target === e.currentTarget && toggle()}>
        {tabs.map((t, i) => (
          <span
            key={t}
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
        <span className="panel-fold" title={collapsed ? 'Expand panel' : 'Collapse panel'} onPointerDown={(e) => e.stopPropagation()} onClick={toggle}>
          <Icon name={collapsed ? 'chevronDown' : 'chevronUp'} size={12} />
        </span>
        <span
          className="panel-menu"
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
      {collapsed ? null : <div className="panel-body">{page ?? <div className="empty">{tabs[active]}: not available yet</div>}</div>}
      {collapsed ? null : <div className="panel-resize" title="Drag to resize; double-click to reset" onPointerDown={resize} onDoubleClick={resetSize} />}
      {menuAt ? <PopupMenu items={items} x={menuAt.x} y={menuAt.y} close={() => setMenuAt(null)} /> : null}
    </section>
  )
}

export function ImageCanvas({ width, height, data, className }: { width: number; height: number; data: Uint8ClampedArray | null; className?: string }) {
  const ref = useRef<HTMLCanvasElement>(null)
  useEffect(() => {
    const canvas = ref.current
    if (!canvas || !data || width === 0 || height === 0) return
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.putImageData(new ImageData(data as Uint8ClampedArray<ArrayBuffer>, width, height), 0, 0)
  }, [data, width, height])
  return <canvas ref={ref} width={Math.max(1, width)} height={Math.max(1, height)} className={className} />
}

export function Check({ label, checked, onChange, disabled }: { label: string; checked: boolean; onChange?: (v: boolean) => void; disabled?: boolean }) {
  return (
    <span className={disabled ? 'check disabled' : 'check'} onPointerUp={() => !disabled && onChange?.(!checked)}>
      <span className={checked ? 'check-box on' : 'check-box'}>{checked ? '✓' : ''}</span>
      <span>{label}</span>
    </span>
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

export function NumberInput({ value, min, max, unit, onChange }: { value: number; min: number; max: number; unit?: string; onChange: (v: number) => void }) {
  const text = unit ? `${value} ${unit}` : `${value}`
  const handled = useRef(false)
  const commit = (input: HTMLInputElement) => {
    const v = parseFloat(input.value)
    if (!Number.isFinite(v)) {
      input.value = text
      return
    }
    const next = Math.min(max, Math.max(min, Math.round(v)))
    input.value = unit ? `${next} ${unit}` : `${next}`
    if (next !== value) onChange(next)
  }
  return (
    <input
      key={value}
      className="number-input"
      defaultValue={text}
      onFocus={(e) => e.currentTarget.select()}
      onKeyDown={(e) => {
        const input = e.currentTarget
        if (e.key === 'Enter') {
          handled.current = true
          commit(input)
          input.blur()
        } else if (e.key === 'Escape') {
          const edited = input.value !== text
          handled.current = true
          input.value = text
          input.blur()
          if (edited) e.stopPropagation()
        } else {
          e.stopPropagation()
        }
      }}
      onBlur={(e) => {
        if (handled.current) {
          handled.current = false
          return
        }
        commit(e.currentTarget)
      }}
    />
  )
}

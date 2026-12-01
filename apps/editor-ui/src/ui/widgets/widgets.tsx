import { createContext, useCallback, useContext, useEffect, useId, useLayoutEffect, useRef, useState, type ReactNode, type RefObject } from 'react'
import { parseHex, rgbToHex } from '../../model/color.ts'
import type { Rgb } from '../../model/types.ts'
import { evaluateNumber, formatNumber, joinUnit } from '../../model/numberExpr.ts'
import { store, useApp } from '../../state/store.ts'
import { dragSession } from './drag.ts'
import { PopupMenu, type MenuEntry } from './popupMenu.tsx'
import { Popover } from './popover.tsx'
import { openColorPicker } from './pickerRequest.ts'
import { listKey, TypeAhead } from './menuKeys.ts'
import { fieldKeyAction } from './fieldKeys.ts'

const GLYPHS = {
  move: 0xe121,
  artboard: 0xe291,
  marquee: 0xe1cb,
  eyedropper: 0xe13b,
  brush: 0xe1d3,
  pressureOpacity: 0xe4e1,
  pressureSize: 0xe130,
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
  brushCleaning: 0xe666,
  patch: 0xe509,
  contentAwareMove: 0xe1c4,
  pencil: 0xe1f9,
  patternStamp: 0xe4ff,
  polygonShape: 0xe0f3,
  triangleShape: 0xe192,
  shapes: 0xe4b3,
  perspectiveCrop: 0xe257,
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
  curvaturePen: 0xe38b,
  importFile: 0xe22f,
  magnet: 0xe2b5,
  alignLeft: 0xe185,
  alignCenter: 0xe182,
  alignRight: 0xe183,
  alignJustify: 0xe184,
  alignTop: 0xe185,
  alignMiddle: 0xe182,
  alignBottom: 0xe183,
  alignJustifyColumns: 0xe184,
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
  typeMask: 0xe6ea,
  verticalType: 0xe198,
  verticalTypeMask: 0xe6ea,
  note: 0xe303,
  count: 0xe0ef,
  pen: 0xe131,
  pathSelect: 0xe1c3,
  directSelect: 0xe11f,
  stamp: 0xe3bb,
  sparkles: 0xe412,
  triangle: 0xe192,
  pointer: 0xe1e8,
  quickSel: 0xe2e8,
  objectSel: 0xe509,
  ruler: 0xe14b,
  sampler: 0xe0ac,
  blend: 0xe59c,
  rotateCw: 0xe149,
  rotateCcw: 0xe148,
  shrink: 0xe220,
  expand: 0xe21a,
  camera: 0xe064,
  symmetry: 0xe35e,
  airbrush: 0xe495,
  settings: 0xe154,
  mixer: 0xe2e7,
} as const

export type IconName = keyof typeof GLYPHS

const QUARTER_TURN: ReadonlySet<IconName> = new Set(['verticalType', 'verticalTypeMask', 'alignTop', 'alignMiddle', 'alignBottom', 'alignJustifyColumns'])

export function Icon({ name, size }: { name: IconName; size?: number }) {
  const turn = QUARTER_TURN.has(name) ? { transform: 'rotate(90deg)' } : undefined
  return (
    <i className="icon" aria-hidden="true" style={size || turn ? { ...(size ? { fontSize: size } : {}), ...turn } : undefined}>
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
const FieldLabel = createContext<string | undefined>(undefined)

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

function useSelectOnFocus() {
  const fresh = useRef(false)
  return {
    onMouseDown: (e: React.MouseEvent<HTMLInputElement>) => {
      fresh.current = document.activeElement !== e.currentTarget
    },
    onMouseUp: (e: React.MouseEvent<HTMLInputElement>) => {
      if (fresh.current && e.currentTarget.selectionStart === e.currentTarget.selectionEnd) {
        e.preventDefault()
        e.currentTarget.select()
      }
      fresh.current = false
    },
  }
}

export interface NumberFieldProps {
  readonly value: number
  readonly min: number
  readonly max: number
  readonly step?: number
  readonly unit?: string
  readonly format?: (v: number) => string
  readonly onChange: (v: number) => void
  readonly onCommit?: (v: number) => void
  readonly live?: boolean
  readonly scrub?: boolean
  readonly emptyValue?: number
  readonly className?: string
  readonly width?: number
  readonly autoFocus?: boolean
  readonly disabled?: boolean
  readonly title?: string
  readonly label?: string
  readonly onSubmit?: () => void
  readonly onCancel?: () => void
}

export function NumberField({
  value,
  min,
  max,
  step = 1,
  unit,
  format,
  onChange,
  onCommit,
  live = false,
  scrub = true,
  emptyValue,
  className = 'number-input',
  width,
  autoFocus,
  disabled,
  title,
  label,
  onSubmit,
  onCancel,
}: NumberFieldProps) {
  const register = useContext(ScrubContext)
  const fieldLabel = useContext(FieldLabel)
  useEffect(() => {
    if (scrub && onCommit && !disabled) register?.({ value, min, max, step, onChange, onCommit })
  })
  useEffect(() => () => register?.(null), [register])
  const [draft, setDraftState] = useState<string | null>(null)
  const draftRef = useRef<string | null>(null)
  const setDraft = (d: string | null) => {
    draftRef.current = d
    setDraftState(d)
  }
  const latest = useRef(value)
  latest.current = value
  const focused = useRef(value)
  const selectOnFocus = useSelectOnFocus()
  const shown = joinUnit(format ? format(value) : formatNumber(value, step), unit)
  const snap = (raw: number) => Math.min(max, Math.max(min, Number((Math.round(raw / step) * step).toFixed(6))))
  const parse = (text: string) => {
    const v = text.trim() === '' && emptyValue !== undefined ? emptyValue : evaluateNumber(text)
    return v === null ? null : snap(v)
  }
  const apply = (v: number, commit: boolean) => {
    const changed = v !== latest.current
    latest.current = v
    if (changed) onChange(v)
    if (commit && (changed || live)) onCommit?.(v)
  }
  const commitDraft = () => {
    const text = draftRef.current
    if (text === null) return
    setDraft(null)
    const v = parse(text)
    if (v !== null) apply(v, true)
  }
  return (
    <input
      className={className}
      style={width ? { width } : undefined}
      value={draft ?? shown}
      autoFocus={autoFocus}
      disabled={disabled}
      title={title}
      aria-label={label ?? fieldLabel}
      {...selectOnFocus}
      onFocus={(e) => {
        focused.current = latest.current
        e.currentTarget.select()
      }}
      onChange={(e) => {
        if (document.activeElement !== e.currentTarget) return
        setDraft(e.target.value)
        if (!live) return
        const v = parse(e.target.value)
        if (v !== null) apply(v, false)
      }}
      onBlur={commitDraft}
      onKeyDown={(e) => {
        const action = onSubmit || onCancel ? fieldKeyAction(e.key, draftRef.current, draftRef.current === null ? null : parse(draftRef.current), latest.current) : null
        if (action === 'cancel' && onCancel) {
          e.stopPropagation()
          setDraft(null)
          e.currentTarget.blur()
          onCancel()
          return
        }
        if (action && action !== 'cancel' && onSubmit) {
          e.stopPropagation()
          e.preventDefault()
          const input = e.currentTarget
          if (action === 'submit') {
            setDraft(null)
            input.blur()
            onSubmit()
            return
          }
          if (action === 'revert') setDraft(null)
          else commitDraft()
          requestAnimationFrame(() => input.select())
          return
        }
        if (e.key === 'Enter') {
          commitDraft()
          e.currentTarget.blur()
          return
        }
        if (e.key === 'Escape') {
          const editing = draftRef.current !== null
          setDraft(null)
          if (editing && live) apply(focused.current, false)
          e.currentTarget.blur()
          if (editing) e.stopPropagation()
          return
        }
        e.stopPropagation()
        if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
          e.preventDefault()
          setDraft(null)
          apply(snap(latest.current + (e.key === 'ArrowUp' ? 1 : -1) * step * (e.shiftKey ? 10 : 1)), true)
        }
      }}
    />
  )
}

export function ColorField({ value, onChange, live = true }: { value: Rgb; onChange: (c: Rgb) => void; live?: boolean }) {
  const shown = rgbToHex(value)
  const [draft, setDraft] = useState<string | null>(null)
  const selectOnFocus = useSelectOnFocus()
  const focused = useRef<Rgb>(value)
  const commit = () => {
    if (draft === null) return
    const c = parseHex(draft)
    setDraft(null)
    if (c && rgbToHex(c) !== shown) onChange(c)
  }
  return (
    <span className="style-color">
      <span
        className="style-swatch"
        style={{ background: shown }}
        role="button"
        aria-label="Pick color"
        title="Click to pick a color"
        onPointerUp={() => openColorPicker('Color', value, onChange, live)}
      />
      <input
        value={draft ?? shown}
        {...selectOnFocus}
        onFocus={(e) => {
          focused.current = value
          e.currentTarget.select()
        }}
        onChange={(e) => {
          if (document.activeElement !== e.currentTarget) return
          setDraft(e.target.value)
          const c = live ? parseHex(e.target.value) : null
          if (c) onChange(c)
        }}
        onBlur={commit}
        onKeyDown={(e) => {
          if (e.key === 'Enter') {
            commit()
            e.currentTarget.blur()
            return
          }
          if (e.key === 'Escape') {
            const editing = draft !== null
            setDraft(null)
            if (editing && live && rgbToHex(focused.current) !== shown) onChange(focused.current)
            e.currentTarget.blur()
            if (editing) e.stopPropagation()
            return
          }
          e.stopPropagation()
        }}
      />
    </span>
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
  return (
    <div className={number === null && !unit ? 'slider-wrap bare' : 'slider-wrap'} style={{ width }}>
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
        <NumberField
          className="slider-number"
          value={value}
          min={min}
          max={max}
          step={step}
          format={() => number}
          scrub={false}
          onChange={onChange}
          {...(onCommit ? { onCommit } : {})}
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
  const ref = useRef<HTMLSpanElement>(null)
  const moved = useRef(false)
  const labelEl = useRef<HTMLSpanElement>(null)
  const truncated = useTruncated(labelEl, label)
  return (
    <span className="pop-slider" ref={ref}>
      <span
        ref={labelEl}
        className={truncated ? 'field-label scrub clipped' : 'field-label scrub'}
        title={truncated ? `${label}\n${SCRUB_HINT}` : SCRUB_HINT}
        onPointerDown={(e) => {
          if (e.button !== 0) return
          e.preventDefault()
          scrubDrag(e, { value, min, max, step, onChange, onCommit }, moved)
        }}
      >
        <span key={truncated ? 'clip' : 'fit'}>{label}</span>
      </span>
      <span className="pop-slider-box">
        <NumberField className="" label={label.replace(/:\s*$/, '')} value={value} min={min} max={max} step={step} unit={unit} scrub={false} onChange={onChange} onCommit={onCommit} />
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
        <Popover anchor={ref} align="end" gap={4} onClose={() => setOpen(false)} className="pop-slider-pop">
          <Slider value={value} min={min} max={max} step={step} onChange={onChange} onCommit={onCommit} width={150} />
        </Popover>
      ) : null}
    </span>
  )
}

const SCRUB_HINT = 'Drag left or right to change the value (Shift: faster, Option: finer)'

export function useTruncated(ref: RefObject<HTMLElement | null>, text: string): boolean {
  const [truncated, setTruncated] = useState(false)
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    const check = () => setTruncated(el.scrollWidth > el.clientWidth + 0.5)
    check()
    const watch = new ResizeObserver(check)
    watch.observe(el)
    return () => watch.disconnect()
  }, [ref, text])
  return truncated
}

export function Field({ label, name, children }: { label: string; name?: string; children: ReactNode }) {
  const scrub = useRef<Scrub | null>(null)
  const moved = useRef(false)
  const [scrubbable, setScrubbable] = useState(false)
  const register = useCallback((s: Scrub | null) => {
    scrub.current = s
    setScrubbable(s !== null)
  }, [])
  const labelId = useId()
  const control = useRef<HTMLSpanElement>(null)
  const labelEl = useRef<HTMLSpanElement>(null)
  const truncated = useTruncated(labelEl, label)
  useLayoutEffect(() => {
    for (const el of control.current?.querySelectorAll('input, select, textarea, [role=combobox]') ?? []) {
      if (!el.hasAttribute('aria-label') && !el.hasAttribute('aria-labelledby')) el.setAttribute('aria-labelledby', labelId)
    }
  })
  const hint = scrubbable ? SCRUB_HINT : undefined
  return (
    <ScrubContext.Provider value={register}>
      <FieldLabel.Provider value={name ?? label.replace(/:\s*$/, '')}>
      <div className="field">
        <span
          ref={labelEl}
          id={labelId}
          className={['field-label', scrubbable ? 'scrub' : '', truncated ? 'clipped' : ''].filter(Boolean).join(' ')}
          title={truncated ? (hint ? `${label}\n${hint}` : label) : hint}
          onPointerDown={(e) => {
            if (!scrub.current || e.button !== 0) return
            e.preventDefault()
            scrubDrag(e, scrub.current, moved)
          }}
        >
          <span key={truncated ? 'clip' : 'fit'}>{label}</span>
        </span>
        <span className="field-control" ref={control}>
          {children}
        </span>
      </div>
      </FieldLabel.Provider>
    </ScrubContext.Provider>
  )
}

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
    <span
      className={disabled ? 'check disabled' : 'check'}
      role="checkbox"
      aria-checked={checked}
      aria-disabled={disabled || undefined}
      tabIndex={disabled ? -1 : 0}
      onPointerUp={() => !disabled && onChange?.(!checked)}
      onKeyDown={(e) => {
        if (e.key !== ' ' || e.metaKey || e.ctrlKey || e.altKey) return
        e.preventDefault()
        e.stopPropagation()
        if (!disabled) onChange?.(!checked)
      }}
    >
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


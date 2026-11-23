import { useEffect, useRef, useState, type ReactNode } from 'react'
import { store, useApp } from '../core/store.ts'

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
  alignLeft: 0xe185,
  alignCenter: 0xe182,
  alignRight: 0xe183,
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
} as const

export type IconName = keyof typeof GLYPHS

export function Icon({ name, size }: { name: IconName; size?: number }) {
  return (
    <i className="icon" style={size ? { fontSize: size } : undefined}>
      {String.fromCodePoint(GLYPHS[name])}
    </i>
  )
}

// A value slider as in Photoshop: a thin track with a round thumb, and (when `format`
// gives a number) an editable number box with the unit after it. `width` is the whole
// control's width; inside dialogs and panels CSS stretches it to the shared column.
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
  const latest = useRef(value)
  latest.current = value
  // The typed text lives in a ref too: Escape clears it and then blurs, and the
  // blur handler must see the cleared value, not this render's draft.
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
  // "40 px" -> number "40", unit "px"; a format without a number shows no box.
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
          const move = (ev: PointerEvent) => set(ev.clientX)
          const up = () => {
            window.removeEventListener('pointermove', move)
            window.removeEventListener('pointerup', up)
            onCommit?.(latest.current)
          }
          window.addEventListener('pointermove', move)
          window.addEventListener('pointerup', up)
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
            e.stopPropagation()
            if (e.key === 'Enter') {
              commitDraft()
              e.currentTarget.blur()
            } else if (e.key === 'Escape') {
              setDraft(null)
              e.currentTarget.blur()
            } else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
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

export function Field({ label, children }: { label: string; children: ReactNode }) {
  return (
    <label className="field">
      <span className="field-label">{label}</span>
      {children}
    </label>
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

export function Panel({ id, tabs, pages, grow }: { id: string; tabs: readonly string[]; pages: readonly ReactNode[]; grow?: boolean }) {
  const active = useApp((s) => Math.min(s.tabs[id] ?? 0, tabs.length - 1))
  const page = pages[active]
  return (
    <section className={grow ? 'panel grow' : 'panel'} data-panel={id} data-tab={tabs[active]}>
      <header className="panel-tabs">
        {tabs.map((t, i) => (
          <span key={t} className={i === active ? 'panel-tab active' : 'panel-tab'} onPointerDown={() => store.set((s) => ({ tabs: { ...s.tabs, [id]: i } }))}>
            {t}
          </span>
        ))}
        <span className="panel-menu">
          <Icon name="ellipsis" size={14} />
        </span>
      </header>
      <div className="panel-body">{page ?? <div className="empty">{tabs[active]}: not available yet</div>}</div>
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

export function NumberInput({ value, min, max, unit, onChange }: { value: number; min: number; max: number; unit?: string; onChange: (v: number) => void }) {
  const text = unit ? `${value} ${unit}` : `${value}`
  const commit = (input: HTMLInputElement) => {
    const v = parseFloat(input.value)
    if (Number.isFinite(v)) onChange(Math.min(max, Math.max(min, Math.round(v))))
    else input.value = text
  }
  return (
    <input
      key={value}
      className="number-input"
      defaultValue={text}
      onKeyDown={(e) => {
        e.stopPropagation()
        if (e.key === 'Enter') {
          commit(e.target as HTMLInputElement)
          ;(e.target as HTMLInputElement).blur()
        }
      }}
      onBlur={(e) => commit(e.target)}
    />
  )
}

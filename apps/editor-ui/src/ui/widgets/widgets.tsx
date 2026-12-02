import { createContext, useCallback, useContext, useEffect, useId, useLayoutEffect, useRef, useState, type ReactNode, type RefObject } from 'react'
import { parseHex, rgbToHex } from '../../model/color.ts'
import type { Rgb } from '../../model/types.ts'
import { evaluateNumber, formatNumber, joinUnit } from '../../model/numberExpr.ts'
import { dragSession } from './drag.ts'
import { Popover } from './popover.tsx'
import { openColorPicker } from './pickerRequest.ts'
import { fieldKeyAction } from './fieldKeys.ts'
import { Icon } from './icons.tsx'
import { FieldLabel } from './fieldLabel.ts'

export { Icon, type IconName } from './icons.tsx'
export { Dropdown } from './dropdown.tsx'
export { Panel, Section } from './panel.tsx'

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

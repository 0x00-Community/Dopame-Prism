import { useId, useLayoutEffect, useMemo, useRef, useState } from 'react'
import { cssFont, findFamily, fontMenuKey, pickStyle, searchFamilies, stylesOf, visibleRows } from '../../model/fontMenu.ts'
import { useFontList } from '../hooks/fonts.ts'
import { Dropdown } from './dropdown.tsx'
import { Popover } from './popover.tsx'

const ROW = 24
const VIEW = 336

export function FontFamilyField({ value, onChange, width = 150, label = 'Font family' }: { value: string; onChange: (family: string) => void; width?: number; label?: string }) {
  const fonts = useFontList()
  const [open, setOpen] = useState(false)
  const [query, setQuery] = useState<string | null>(null)
  const [active, setActive] = useState<number | null>(null)
  const [scroll, setScroll] = useState(0)
  const box = useRef<HTMLDivElement>(null)
  const input = useRef<HTMLInputElement>(null)
  const scroller = useRef<HTMLDivElement>(null)
  const id = useId()
  const shown = useMemo(() => searchFamilies(fonts.families, query ?? ''), [fonts.families, query])
  const installed = fonts.state !== 'ready' || !!findFamily(fonts.families, value)
  const show = () => {
    const at = shown.findIndex((f) => f.family.toLowerCase() === value.toLowerCase())
    setQuery(null)
    setActive(at >= 0 ? at : null)
    setOpen(true)
  }
  const hide = () => {
    setOpen(false)
    setQuery(null)
    setActive(null)
  }
  const choose = (i: number) => {
    const f = shown[i]
    hide()
    input.current?.blur()
    if (f && f.family !== value) onChange(f.family)
  }
  useLayoutEffect(() => {
    const el = scroller.current
    if (!open || !el) return
    if (active === null) {
      el.scrollTop = 0
      setScroll(0)
      return
    }
    const top = active * ROW
    if (top < el.scrollTop) el.scrollTop = top
    else if (top + ROW > el.scrollTop + el.clientHeight) el.scrollTop = top + ROW - el.clientHeight
    setScroll(el.scrollTop)
  }, [open, active, shown])
  const rows = visibleRows(scroll, VIEW, ROW, shown.length)
  const keyDown = (e: React.KeyboardEvent<HTMLInputElement>) => {
    if (!open) {
      if (e.key === 'ArrowDown' || e.key === 'ArrowUp' || e.key === 'Enter') {
        e.preventDefault()
        show()
      }
      return
    }
    const act = fontMenuKey(e.key, shown.length, active, Math.floor(VIEW / ROW))
    if (act.kind === 'none') return
    e.preventDefault()
    e.stopPropagation()
    if (act.kind === 'move') setActive(act.to)
    else if (act.kind === 'choose') choose(act.at)
    else hide()
  }
  return (
    <div className="font-field" style={{ width }} ref={box}>
      <input
        ref={input}
        className={installed ? 'font-input' : 'font-input missing'}
        role="combobox"
        aria-label={label}
        aria-autocomplete="list"
        aria-expanded={open}
        aria-controls={open ? `${id}-list` : undefined}
        aria-activedescendant={open && active !== null ? `${id}-${active}` : undefined}
        title={installed ? value : `${value} is not installed`}
        spellCheck={false}
        value={query ?? (installed ? value : `[${value}]`)}
        onPointerDown={() => {
          if (!open) show()
        }}
        onFocus={(e) => e.currentTarget.select()}
        onChange={(e) => {
          setQuery(e.target.value)
          setOpen(true)
          setActive(searchFamilies(fonts.families, e.target.value).length > 0 ? 0 : null)
        }}
        onKeyDown={keyDown}
        onBlur={hide}
      />
      {open ? (
        <Popover anchor={box} onClose={hide} className="font-menu" minWidth={Math.max(width, 260)}>
          <div
            ref={scroller}
            className="font-scroll"
            style={{ height: Math.min(VIEW, Math.max(ROW, shown.length * ROW)) }}
            onScroll={(e) => setScroll(e.currentTarget.scrollTop)}
            onPointerDown={(e) => e.preventDefault()}
          >
            {shown.length === 0 ? (
              <div className="font-empty">No font matches “{query}”</div>
            ) : (
              <div id={`${id}-list`} role="listbox" aria-label={label} className="font-rows" style={{ height: shown.length * ROW }}>
                {shown.slice(rows.start, rows.end).map((f, k) => {
                  const i = rows.start + k
                  const face = f.styles.find((s) => s.style === pickStyle(f.styles, 'Regular'))
                  const selected = f.family.toLowerCase() === value.toLowerCase()
                  return (
                    <div
                      key={f.family}
                      id={`${id}-${i}`}
                      role="option"
                      aria-selected={selected}
                      className={['font-row', selected ? 'selected' : '', i === active ? 'active' : ''].filter(Boolean).join(' ')}
                      style={{ top: i * ROW, height: ROW }}
                      onPointerEnter={() => setActive(i)}
                      onPointerUp={() => choose(i)}
                    >
                      <span className="font-name">{f.family}</span>
                      <span className="font-sample" style={cssFont(f.family, face?.style ?? 'Regular', face)}>
                        Sample
                      </span>
                    </div>
                  )
                })}
              </div>
            )}
          </div>
          {fonts.state === 'fallback' ? <div className="font-note" title={fonts.detail}>Built-in list: installed fonts unavailable</div> : null}
        </Popover>
      ) : null}
    </div>
  )
}

export function FontStyleField({ family, value, onChange, width = 100, label = 'Font style' }: { family: string; value: string; onChange: (style: string) => void; width?: number; label?: string }) {
  const fonts = useFontList()
  const faces = stylesOf(fonts.families, family)
  const options = faces.map((f) => ({ id: f.style, label: f.style }))
  const known = options.some((o) => o.id === value)
  return <Dropdown<string> value={value} options={known ? options : [{ id: value, label: `[${value}]` }, ...options]} width={width} label={label} onChange={onChange} />
}

export function useStyleFor(): (family: string, current: string) => string {
  const fonts = useFontList()
  return (family, current) => pickStyle(stylesOf(fonts.families, family), current)
}

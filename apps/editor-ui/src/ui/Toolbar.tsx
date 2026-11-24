import { useLayoutEffect, useRef, useState, type CSSProperties } from 'react'
import * as actions from '../core/actions.ts'
import { store, useApp, useDoc } from '../core/store.ts'
import { rgbToHex } from '../core/color.ts'
import { Popover } from './popover.tsx'
import { Icon } from './widgets.tsx'
import { GROUPS, chooseTool } from './toolDefs.ts'

const grey = (c: readonly number[]): [number, number, number] => {
  const v = Math.round((299 * c[0]! + 587 * c[1]! + 114 * c[2]!) / 1000)
  return [v, v, v]
}

type Fit = { readonly h: number; readonly m: number; readonly keep: number }

const LADDER: ReadonlyArray<readonly [number, number]> = [
  [32, 4],
  [31, 4],
  [30, 4],
  [29, 4],
  [28, 4],
  [28, 3],
  [28, 2],
  [27, 2],
  [26, 2],
]

const SLOTS = GROUPS.filter((g) => g !== 'separator').length
const SEPARATORS = GROUPS.length - SLOTS

function fitToolbar(room: number, natural: number): Fit {
  const available = room - 2
  const height = (h: number, m: number) => natural - (SLOTS + 1) * (32 - h) - (SEPARATORS + 1) * 2 * (4 - m)
  for (const [h, m] of LADDER) if (height(h, m) <= available) return { h, m, keep: SLOTS }
  const [h, m] = LADDER[LADDER.length - 1]!
  let over = height(h, m) + h + 2 - available
  let keep = SLOTS
  for (let i = GROUPS.length - 1; i >= 0 && over > 0; i--) {
    const g = GROUPS[i]!
    over -= g === 'separator' ? 1 + 2 * m + 2 : h + 2
    if (g !== 'separator') keep--
  }
  return { h, m, keep: Math.max(1, keep) }
}

export function Toolbar() {
  const tool = useApp((s) => s.tool)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const onMask = !!useDoc()?.maskTarget
  const groupTool = useApp((s) => s.groupTool)
  const flyout = useApp((s) => s.flyout)
  const hold = useRef<ReturnType<typeof setTimeout> | null>(null)
  const ref = useRef<HTMLElement>(null)
  const natural = useRef(0)
  const slots = useRef<Record<string, HTMLDivElement | null>>({})
  const [fit, setFit] = useState<Fit>({ h: 32, m: 4, keep: SLOTS })
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    natural.current = el.scrollHeight
    const update = () => {
      const next = fitToolbar(el.clientHeight, natural.current)
      setFit((f) => (f.h === next.h && f.m === next.m && f.keep === next.keep ? f : next))
    }
    const watch = new ResizeObserver(update)
    watch.observe(el)
    update()
    return () => watch.disconnect()
  }, [])
  useLayoutEffect(() => {
    const el = ref.current
    if (!el || el.scrollHeight <= el.clientHeight || fit.keep <= 1) return
    const step = LADDER.findIndex(([h, m]) => h === fit.h && m === fit.m)
    const next = LADDER[step + 1]
    setFit(next && fit.keep === SLOTS ? { h: next[0], m: next[1], keep: SLOTS } : { ...fit, keep: fit.keep - 1 })
  }, [fit])
  let seen = 0
  const hidden = GROUPS.filter((g) => g !== 'separator' && ++seen > fit.keep) as Exclude<(typeof GROUPS)[number], 'separator'>[]
  const lastKept = GROUPS.findIndex((g) => g !== 'separator' && hidden.includes(g))
  const overflowActive = hidden.some((g) => g.tools.some((t) => t.id === tool))
  return (
    <aside ref={ref} className="toolbar" style={{ '--tool-h': `${fit.h}px`, '--sep-m': `${fit.m}px` } as CSSProperties}>
      <div className="toolbar-grip" />
      {GROUPS.map((group, i) => {
        if (lastKept >= 0 && i >= lastKept) return null
        if (group === 'separator') return <div key={i} className="tool-separator" />
        const shown = group.tools.find((t) => t.id === (groupTool[group.key] ?? group.tools[0]!.id)) ?? group.tools[0]!
        const active = group.tools.some((t) => t.id === tool)
        const many = group.tools.length > 1
        return (
          <div
            key={group.key}
            className="tool-slot"
            ref={(el) => {
              slots.current[group.key] = el
            }}
          >
            <button
              className={active ? 'tool active' : 'tool'}
              title={shown.key ? `${shown.label} (${shown.key})` : shown.label}
              aria-label={shown.label}
              onPointerDown={(e) => {
                if (e.button === 2 && many) {
                  store.set({ flyout: group.key })
                  return
                }
                chooseTool(shown.id)
                if (many) hold.current = setTimeout(() => store.set({ flyout: group.key }), 450)
              }}
              onPointerUp={() => {
                if (hold.current) clearTimeout(hold.current)
                hold.current = null
              }}
              onContextMenu={(e) => e.preventDefault()}
            >
              <Icon name={shown.icon} size={17} />
              {many ? <span className="tool-more" /> : null}
            </button>
            {flyout === group.key ? (
              <Popover
                anchor={() => {
                  const slot = slots.current[group.key]?.getBoundingClientRect()
                  const bar = ref.current?.getBoundingClientRect()
                  return slot && bar ? new DOMRect(bar.left, slot.top, bar.width, slot.height) : null
                }}
                side="right"
                owner={{ current: slots.current[group.key] ?? null }}
                onClose={() => store.set({ flyout: null })}
                className="tool-flyout"
              >
                {group.tools.map((t) => (
                  <div key={t.id} className="tool-flyout-item" onPointerUp={() => chooseTool(t.id)}>
                    <span className="tool-flyout-mark">{t.id === shown.id ? '■' : ''}</span>
                    <Icon name={t.icon} size={15} />
                    <span className="tool-flyout-label">{t.label}</span>
                    <span className="muted">{t.key}</span>
                  </div>
                ))}
              </Popover>
            ) : null}
          </div>
        )
      })}
      {hidden.length ? (
        <div
          className="tool-slot"
          ref={(el) => {
            slots.current.more = el
          }}
        >
          <button
            className={overflowActive ? 'tool active' : 'tool'}
            title="More tools"
            aria-label="More tools"
            onPointerDown={() => store.set({ flyout: flyout === 'more' ? null : 'more' })}
          >
            <Icon name="ellipsis" size={17} />
          </button>
          {flyout === 'more' ? (
            <Popover
              anchor={() => {
                const slot = slots.current.more?.getBoundingClientRect()
                const bar = ref.current?.getBoundingClientRect()
                return slot && bar ? new DOMRect(bar.left, slot.top, bar.width, slot.height) : null
              }}
              side="right"
              owner={{ current: slots.current.more ?? null }}
              onClose={() => store.set({ flyout: null })}
              className="tool-flyout"
            >
              {hidden.map((g, i) => (
                <div key={g.key}>
                  {i > 0 ? <div className="menu-separator" /> : null}
                  {g.tools.map((t) => (
                    <div key={t.id} className="tool-flyout-item" onPointerUp={() => chooseTool(t.id)}>
                      <span className="tool-flyout-mark">{t.id === tool ? '■' : ''}</span>
                      <Icon name={t.icon} size={15} />
                      <span className="tool-flyout-label">{t.label}</span>
                      <span className="muted">{t.key}</span>
                    </div>
                  ))}
                </div>
              ))}
            </Popover>
          ) : null}
        </div>
      ) : null}
      <div className="tool-separator" />
      <div className="color-chips">
        <span className="chip bg" style={{ background: rgbToHex(onMask ? grey(bg) : bg) }} onPointerUp={() => actions.swapColors()} />
        <span className="chip fg" style={{ background: rgbToHex(onMask ? grey(fg) : fg) }} />
        <span className="chip-swap" title="Switch Foreground and Background Colors (X)" onPointerUp={() => actions.swapColors()}>
          <Icon name="swap" size={10} />
        </span>
        <span className="chip-reset" title="Default Foreground and Background Colors (D)" onPointerUp={() => actions.resetColors()}>
          <span />
          <span />
        </span>
      </div>
      <QuickMaskButton />
    </aside>
  )
}

function QuickMaskButton() {
  const on = !!useDoc()?.quickMask
  return (
    <button className={on ? 'tool quick-mask active' : 'tool quick-mask'} title="Edit in Quick Mask Mode (Q)" aria-label="Quick Mask" onPointerDown={() => actions.toggleQuickMask()}>
      <span className="quick-mask-icon" />
    </button>
  )
}

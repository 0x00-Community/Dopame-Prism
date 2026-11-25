import { useLayoutEffect, useMemo, useRef, useState, type CSSProperties } from 'react'
import * as actions from '../../actions/index.ts'
import { store, useApp, useDoc } from '../../state/store.ts'
import { rgbToHex } from '../../model/color.ts'
import { Popover } from '../widgets/popover.tsx'
import { openColorPicker } from '../widgets/pickerRequest.ts'
import { Icon } from '../widgets/widgets.tsx'
import { dragSession } from '../widgets/drag.ts'
import { GROUPS, arrange, chooseTool, nextInGroup, type ToolGroup } from './toolDefs.ts'

const grey = (c: readonly number[]): [number, number, number] => {
  const v = Math.round((299 * c[0]! + 587 * c[1]! + 114 * c[2]!) / 1000)
  return [v, v, v]
}

type Fit = { readonly h: number; readonly m: number; readonly keep: number }
type Layout = ReadonlyArray<ToolGroup | 'separator'>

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

const HOLD_MS = 450

function pressTool(button: HTMLElement, group: ToolGroup): void {
  let open = false
  const show = () => {
    if (open) return
    open = true
    store.set({ flyout: group.key })
  }
  const timer = setTimeout(show, HOLD_MS)
  dragSession(
    (ev) => {
      const r = button.getBoundingClientRect()
      if (ev.clientX >= r.left && ev.clientX < r.right && ev.clientY >= r.top && ev.clientY < r.bottom) return
      clearTimeout(timer)
      show()
    },
    (ev) => {
      clearTimeout(timer)
      if (!open || ev.type === 'pointercancel') return
      const row = document.elementFromPoint(ev.clientX, ev.clientY)?.closest<HTMLElement>('[data-tool-id]')
      const id = row?.dataset.toolId
      const pick = group.tools.find((t) => t.id === id)
      if (pick) chooseTool(pick.id)
    },
  )
}

const slotsOf = (layout: Layout) => layout.filter((g) => g !== 'separator').length

function fitToolbar(room: number, natural: number, layout: Layout): Fit {
  const slots = slotsOf(layout)
  const seps = layout.length - slots
  const available = room - 2
  const height = (h: number, m: number) => natural - (slots + 2) * (32 - h) - (seps + 1) * 2 * (4 - m)
  for (const [h, m] of LADDER) if (height(h, m) <= available) return { h, m, keep: slots }
  const [h, m] = LADDER[LADDER.length - 1]!
  let over = height(h, m) - available
  let keep = slots
  for (let i = layout.length - 1; i >= 0 && over > 0; i--) {
    const g = layout[i]!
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
  const extras = useApp((s) => s.toolbarExtras)
  const layout = useMemo(() => arrange(extras), [extras])
  const ref = useRef<HTMLElement>(null)
  const natural = useRef(0)
  const slots = useRef<Record<string, HTMLDivElement | null>>({})
  const full = useMemo<Fit>(() => ({ h: 32, m: 4, keep: slotsOf(layout) }), [layout])
  const [fit, setFit] = useState<Fit>(full)
  useLayoutEffect(() => {
    natural.current = 0
    setFit(full)
  }, [full])
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    const update = () => {
      if (!natural.current) return
      const next = fitToolbar(el.clientHeight, natural.current, layout)
      setFit((f) => (f.h === next.h && f.m === next.m && f.keep === next.keep ? f : next))
    }
    const watch = new ResizeObserver(update)
    watch.observe(el)
    return () => watch.disconnect()
  }, [layout])
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    if (!natural.current) {
      if (fit !== full) return
      natural.current = el.scrollHeight
      const next = fitToolbar(el.clientHeight, natural.current, layout)
      if (next.h !== fit.h || next.m !== fit.m || next.keep !== fit.keep) setFit(next)
      return
    }
    if (el.scrollHeight <= el.clientHeight || fit.keep <= 1) return
    const step = LADDER.findIndex(([h, m]) => h === fit.h && m === fit.m)
    const next = LADDER[step + 1]
    setFit(next && fit.keep === full.keep ? { h: next[0], m: next[1], keep: full.keep } : { ...fit, keep: fit.keep - 1 })
  }, [fit, full, layout])
  let seen = 0
  const overflow = layout.filter((g) => g !== 'separator' && ++seen > fit.keep) as ToolGroup[]
  const cut = layout.findIndex((g) => g !== 'separator' && overflow.includes(g))
  const extraGroups = GROUPS.filter((g) => g !== 'separator' && extras.includes(g.key)) as ToolGroup[]
  const hidden = [...overflow, ...extraGroups]
  const overflowActive = hidden.some((g) => g.tools.some((t) => t.id === tool))
  return (
    <aside ref={ref} className="toolbar" role="toolbar" aria-label="Tools" aria-orientation="vertical" style={{ '--tool-h': `${fit.h}px`, '--sep-m': `${fit.m}px` } as CSSProperties}>
      <div className="toolbar-grip" />
      {layout.map((group, i) => {
        if (cut >= 0 && i >= cut) return null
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
              aria-pressed={active}
              aria-keyshortcuts={shown.key}
              onPointerDown={(e) => {
                if (e.button === 2 && many) {
                  store.set({ flyout: group.key })
                  return
                }
                if (e.button !== 0) return
                if (e.altKey && many) {
                  chooseTool(nextInGroup(group, shown.id))
                  return
                }
                chooseTool(shown.id)
                if (many) pressTool(e.currentTarget, group)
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
                  <div key={t.id} className="tool-flyout-item" data-tool-id={t.id} onPointerUp={() => chooseTool(t.id)}>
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
              <div className="menu-separator" />
              <div className="tool-flyout-item" onPointerUp={() => store.set({ flyout: null, dialog: 'editToolbar' })}>
                <span className="tool-flyout-mark" />
                <span className="tool-flyout-label">Edit Toolbar…</span>
              </div>
            </Popover>
          ) : null}
        </div>
      ) : null}
      <div className="tool-separator" />
      <div className="color-chips">
        <span
          className="chip bg"
          role="button"
          aria-label="Set background color"
          style={{ background: rgbToHex(onMask ? grey(bg) : bg) }}
          onPointerUp={() => openColorPicker('Background Color', bg, (c) => store.set({ bg: c }))}
        />
        <span
          className="chip fg"
          role="button"
          aria-label="Set foreground color"
          style={{ background: rgbToHex(onMask ? grey(fg) : fg) }}
          onPointerUp={() => openColorPicker('Foreground Color', fg, (c) => store.set({ fg: c }))}
        />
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
    <button className={on ? 'tool quick-mask active' : 'tool quick-mask'} title="Edit in Quick Mask Mode (Q)" aria-label="Quick Mask" onPointerDown={() => actions.toggleQuickMask()} onDoubleClick={() => actions.openChannelOptions('Q')}>
      <span className="quick-mask-icon" />
    </button>
  )
}

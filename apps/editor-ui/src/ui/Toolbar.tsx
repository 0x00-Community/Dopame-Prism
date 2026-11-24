import { useLayoutEffect, useRef, useState } from 'react'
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

export function Toolbar() {
  const tool = useApp((s) => s.tool)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const onMask = !!useDoc()?.maskTarget
  const groupTool = useApp((s) => s.groupTool)
  const flyout = useApp((s) => s.flyout)
  const hold = useRef<ReturnType<typeof setTimeout> | null>(null)
  const ref = useRef<HTMLElement>(null)
  const single = useRef(0)
  const slots = useRef<Record<string, HTMLDivElement | null>>({})
  const [two, setTwo] = useState(false)
  useLayoutEffect(() => {
    const el = ref.current
    if (!el) return
    const fit = () => {
      if (!el.classList.contains('two')) single.current = el.scrollHeight
      setTwo(el.clientHeight < single.current)
    }
    const watch = new ResizeObserver(fit)
    watch.observe(el)
    fit()
    return () => watch.disconnect()
  }, [])
  return (
    <aside ref={ref} className={two ? 'toolbar two' : 'toolbar'}>
      <div className="toolbar-grip" />
      {GROUPS.map((group, i) => {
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

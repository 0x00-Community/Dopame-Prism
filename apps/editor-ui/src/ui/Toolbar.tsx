import { useRef } from 'react'
import * as actions from '../core/actions.ts'
import { store, useApp, useDoc } from '../core/store.ts'
import { rgbToHex } from '../core/color.ts'
import { Icon } from './widgets.tsx'
import { GROUPS, chooseTool } from './toolDefs.ts'

export function Toolbar() {
  const tool = useApp((s) => s.tool)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  const groupTool = useApp((s) => s.groupTool)
  const flyout = useApp((s) => s.flyout)
  const hold = useRef<ReturnType<typeof setTimeout> | null>(null)
  return (
    <aside className="toolbar">
      <div className="toolbar-grip" />
      {GROUPS.map((group, i) => {
        if (group === 'separator') return <div key={i} className="tool-separator" />
        const shown = group.tools.find((t) => t.id === (groupTool[group.key] ?? group.tools[0]!.id)) ?? group.tools[0]!
        const active = group.tools.some((t) => t.id === tool)
        const many = group.tools.length > 1
        return (
          <div key={group.key} className="tool-slot">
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
              <div className="tool-flyout">
                {group.tools.map((t) => (
                  <div key={t.id} className="tool-flyout-item" onPointerUp={() => chooseTool(t.id)}>
                    <span className="tool-flyout-mark">{t.id === shown.id ? '■' : ''}</span>
                    <Icon name={t.icon} size={15} />
                    <span className="tool-flyout-label">{t.label}</span>
                    <span className="muted">{t.key}</span>
                  </div>
                ))}
              </div>
            ) : null}
          </div>
        )
      })}
      <div className="tool-separator" />
      <div className="color-chips">
        <span className="chip bg" style={{ background: rgbToHex(bg) }} onPointerUp={() => actions.swapColors()} />
        <span className="chip fg" style={{ background: rgbToHex(fg) }} />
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

// Below the color chips, as in Photoshop: toggles Quick Mask mode (Q).
function QuickMaskButton() {
  const on = !!useDoc()?.quickMask
  return (
    <button className={on ? 'tool quick-mask active' : 'tool quick-mask'} title="Edit in Quick Mask Mode (Q)" aria-label="Quick Mask" onPointerDown={() => actions.toggleQuickMask()}>
      <span className="quick-mask-icon" />
    </button>
  )
}

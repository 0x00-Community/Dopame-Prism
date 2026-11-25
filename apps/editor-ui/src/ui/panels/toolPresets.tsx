import { useRef, useState } from 'react'
import { resetToolSettings, store, useApp } from '../../state/store.ts'
import { allToolPresets, applyToolPreset, createToolPreset, deleteToolPreset, uniquePresetName, type ToolPreset } from '../../actions/toolPresets.ts'
import { close, useCancel, useEnter } from '../dialogs/frame.tsx'
import { PopupMenu } from '../widgets/layerMenus.tsx'
import { Popover, type PopoverAnchor } from '../widgets/popover.tsx'
import { TOOLS } from '../app/toolDefs.ts'
import { Check, Field, Icon, Panel } from '../widgets/widgets.tsx'

const PAINTING = new Set(['brush', 'pencil', 'colorReplace', 'bucket', 'gradient', 'rectangle', 'roundedRect', 'ellipseShape', 'polygonShape', 'lineShape', 'customShape', 'type'])

function usePresets(): { presets: readonly ToolPreset[]; active: string | null } {
  const tool = useApp((s) => s.tool)
  useApp((s) => s.toolPresetsVersion)
  const active = useApp((s) => s.activeToolPreset)
  const currentOnly = useApp((s) => s.toolPresetsCurrentOnly)
  return { presets: allToolPresets().filter((p) => !currentOnly || p.tool === tool), active }
}

function PresetRows({ onPick }: { onPick?: () => void }) {
  const { presets, active } = usePresets()
  if (presets.length === 0) return <div className="empty tool-preset-empty">No presets for the current tool</div>
  return (
    <>
      {presets.map((p) => (
        <div
          key={`${p.user ? 'u' : 'b'}:${p.name}`}
          role="option"
          aria-selected={p.name === active}
          className={p.name === active ? 'tool-preset-row active' : 'tool-preset-row'}
          onPointerUp={() => {
            applyToolPreset(p)
            onPick?.()
          }}
        >
          <Icon name={TOOLS.find((t) => t.id === p.tool)?.icon ?? 'brush'} size={14} />
          <span className="tool-preset-name">{p.name}</span>
          {p.color ? <span className="tool-preset-color" style={{ background: `rgb(${p.color.join(',')})` }} /> : null}
        </div>
      ))}
    </>
  )
}

function CurrentOnly() {
  const currentOnly = useApp((s) => s.toolPresetsCurrentOnly)
  return <Check label="Current Tool Only" checked={currentOnly} onChange={(v) => store.set({ toolPresetsCurrentOnly: v })} />
}

const newPreset = () => store.set({ dialog: 'newToolPreset' })

function deletable(active: string | null): boolean {
  return !!active && allToolPresets().some((p) => p.user && p.name === active)
}

export function ToolPresetPicker({ anchor, onClose }: { anchor: PopoverAnchor; onClose: () => void }) {
  const gear = useRef<HTMLButtonElement>(null)
  const [menu, setMenu] = useState<{ x: number; y: number } | null>(null)
  const active = useApp((s) => s.activeToolPreset)
  const tool = useApp((s) => s.tool)
  return (
    <Popover anchor={anchor} onClose={onClose} className="tool-preset-pop">
      <div className="tool-preset-picker">
        <div className="tool-preset-list" role="listbox" aria-label="Tool presets">
          <PresetRows onPick={onClose} />
        </div>
        <div className="tool-preset-side">
          <button
            title="Create new tool preset"
            aria-label="Create new tool preset"
            onPointerUp={() => {
              onClose()
              newPreset()
            }}
          >
            <Icon name="plus" size={14} />
          </button>
          <button
            ref={gear}
            title="Tool preset options"
            aria-label="Tool preset options"
            onPointerUp={() => {
              const r = gear.current?.getBoundingClientRect()
              if (r) setMenu({ x: r.x, y: r.bottom + 2 })
            }}
          >
            <Icon name="ellipsis" size={14} />
          </button>
        </div>
      </div>
      <div className="tool-preset-foot">
        <CurrentOnly />
      </div>
      {menu ? (
        <PopupMenu
          items={[
            { label: 'New Tool Preset…', run: () => (onClose(), newPreset()) },
            { label: 'Delete Tool Preset', run: () => active && deleteToolPreset(active), disabled: !deletable(active) },
            'separator',
            { label: 'Reset Tool', run: () => resetToolSettings(tool) },
            { label: 'Reset All Tools', run: () => resetToolSettings(null) },
          ]}
          x={menu.x}
          y={menu.y}
          close={() => setMenu(null)}
        />
      ) : null}
    </Popover>
  )
}

function ToolPresetsPage() {
  const active = useApp((s) => s.activeToolPreset)
  useApp((s) => s.toolPresetsVersion)
  return (
    <div className="tool-presets-page">
      <div className="tool-preset-list panel-list" role="listbox" aria-label="Tool presets">
        <PresetRows />
      </div>
      <footer className="panel-footer">
        <CurrentOnly />
        <span className="grow" />
        <button title="Create new tool preset" aria-label="Create new tool preset" onClick={newPreset}>
          <Icon name="plus" size={14} />
        </button>
        <button title="Delete tool preset" aria-label="Delete tool preset" disabled={!deletable(active)} onClick={() => active && deleteToolPreset(active)}>
          <Icon name="trash" size={14} />
        </button>
      </footer>
    </div>
  )
}

export function ToolPresetsPanel() {
  return <Panel id="toolPresets" tabs={['Tool Presets']} pages={[<ToolPresetsPage key="tp" />]} />
}

export function NewToolPresetDialog() {
  const tool = useApp((s) => s.tool)
  const label = TOOLS.find((t) => t.id === tool)?.label ?? 'Tool'
  const [name, setName] = useState(() => uniquePresetName(`${label} 1`))
  const [color, setColor] = useState(false)
  const ok = () => {
    const trimmed = name.trim()
    if (!trimmed) return
    close()
    createToolPreset(uniquePresetName(trimmed), color && PAINTING.has(tool))
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">New Tool Preset</div>
        <div className="dialog-body column adjust">
          <Field label="Name:">
            <input className="dialog-input" aria-label="Preset name" autoFocus value={name} onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
          </Field>
          {PAINTING.has(tool) ? <Check label="Include Color" checked={color} onChange={setColor} /> : null}
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!name.trim()} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

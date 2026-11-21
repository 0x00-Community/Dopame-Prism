import { useState } from 'react'
import * as actions from '../core/actions.ts'
import { rgbToHex, store, useApp, useDoc, type ToolId } from '../core/store.ts'
import { Field, Icon, Slider, type IconName } from './widgets.tsx'

interface MenuItem {
  readonly label: string
  readonly keys?: string
  readonly run?: () => void
  readonly disabled?: boolean
  readonly check?: boolean
}

type MenuEntry = MenuItem | 'separator'

function menus(): Array<[string, MenuEntry[]]> {
  const hasDoc = store.doc !== null
  const s = store.state
  return [
    [
      'File',
      [
        { label: 'New…', keys: '⌘N', run: () => store.set({ dialog: 'new' }) },
        { label: 'Open…', keys: '⌘O', run: () => void actions.openPng() },
        'separator',
        { label: 'Close', keys: '⌘W', run: () => actions.closeDocument(), disabled: !hasDoc },
        'separator',
        { label: 'Place Embedded…', run: () => void actions.placePng(), disabled: !hasDoc },
        { label: 'Export As PNG…', keys: '⇧⌘E', run: () => void actions.exportPng(), disabled: !hasDoc },
      ],
    ],
    [
      'Edit',
      [
        { label: 'Undo', keys: '⌘Z', run: actions.undo, disabled: !hasDoc },
        { label: 'Redo', keys: '⇧⌘Z', run: actions.redo, disabled: !hasDoc },
        'separator',
        { label: 'Fill with Foreground', keys: '⌥⌫', run: () => actions.fillSelection('fg'), disabled: !hasDoc },
        { label: 'Fill with Background', keys: '⌘⌫', run: () => actions.fillSelection('bg'), disabled: !hasDoc },
        { label: 'Clear', keys: '⌫', run: actions.clearSelection, disabled: !hasDoc },
      ],
    ],
    ['Image', [{ label: 'Canvas Size…', disabled: true }, { label: 'Image Size…', disabled: true }, 'separator', { label: 'Adjustments', disabled: true }]],
    [
      'Layer',
      [
        { label: 'New Layer', keys: '⇧⌘N', run: actions.newLayer, disabled: !hasDoc },
        { label: 'Duplicate Layer', keys: '⌘J', run: actions.duplicateLayer, disabled: !hasDoc },
        { label: 'Delete Layer', run: () => actions.deleteLayer(), disabled: !hasDoc },
        'separator',
        { label: 'Merge Down', keys: '⌘E', run: actions.mergeDown, disabled: !hasDoc },
      ],
    ],
    [
      'Select',
      [
        { label: 'All', keys: '⌘A', run: actions.selectAll, disabled: !hasDoc },
        { label: 'Deselect', keys: '⌘D', run: () => actions.setSelection(null), disabled: !hasDoc },
      ],
    ],
    ['Filter', [{ label: 'Blur', disabled: true }, { label: 'Sharpen', disabled: true }, { label: 'Noise', disabled: true }]],
    [
      'View',
      [
        { label: 'Zoom In', keys: '⌘+', run: () => actions.zoomAt(2), disabled: !hasDoc },
        { label: 'Zoom Out', keys: '⌘−', run: () => actions.zoomAt(0.5), disabled: !hasDoc },
        { label: 'Fit on Screen', keys: '⌘0', run: () => actions.fit(), disabled: !hasDoc },
        { label: '100%', keys: '⌘1', run: actions.actualPixels, disabled: !hasDoc },
        'separator',
        { label: 'Performance HUD', check: s.hud, run: () => store.set({ hud: !s.hud }) },
      ],
    ],
    [
      'Window',
      [
        { label: 'Color', check: s.panels.color, run: () => store.set({ panels: { ...s.panels, color: !s.panels.color } }) },
        { label: 'Properties', check: s.panels.properties, run: () => store.set({ panels: { ...s.panels, properties: !s.panels.properties } }) },
        { label: 'Layers', check: s.panels.layers, run: () => store.set({ panels: { ...s.panels, layers: !s.panels.layers } }) },
        { label: 'History', check: s.panels.history, run: () => store.set({ panels: { ...s.panels, history: !s.panels.history } }) },
      ],
    ],
    ['Help', [{ label: 'About Dopame PS', run: () => store.set({ dialog: 'about' }) }, 'separator', { label: 'Benchmark: Reload Layers ×10', run: () => void actions.benchmarkReload(10), disabled: !hasDoc }]],
  ]
}

export function MenuBar() {
  const open = useApp((s) => s.menu)
  useApp((s) => s.docs)
  useApp((s) => s.hud)
  useApp((s) => s.panels)
  return (
    <nav className="menubar">
      <span className="app-mark">Dp</span>
      {menus().map(([title, items]) => (
        <div key={title} className="menu-root">
          <span
            className={open === title ? 'menu-title open' : 'menu-title'}
            onPointerDown={() => store.set({ menu: open === title ? null : title })}
            onPointerEnter={() => open && open !== title && store.set({ menu: title })}
          >
            {title}
          </span>
          {open === title ? (
            <div className="menu-list">
              {items.map((item, i) =>
                item === 'separator' ? (
                  <div key={i} className="menu-separator" />
                ) : (
                  <div
                    key={item.label}
                    className={item.disabled ? 'menu-item disabled' : 'menu-item'}
                    onPointerUp={() => {
                      if (item.disabled) return
                      store.set({ menu: null })
                      item.run?.()
                    }}
                  >
                    <span className="menu-check">{item.check ? '✓' : ''}</span>
                    <span className="menu-label">{item.label}</span>
                    <span className="menu-keys">{item.keys ?? ''}</span>
                  </div>
                ),
              )}
            </div>
          ) : null}
        </div>
      ))}
      <span className="grow" />
      <span className="menubar-right muted">{useApp((s) => (s.backend ? `${s.backend.runtime} · worker ${s.backend.worker}` : ''))}</span>
    </nav>
  )
}

const TOOLS: ReadonlyArray<{ id: ToolId; icon: IconName; label: string; key: string } | 'separator'> = [
  { id: 'move', icon: 'move', label: 'Move Tool', key: 'V' },
  { id: 'marquee', icon: 'marquee', label: 'Rectangular Marquee Tool', key: 'M' },
  'separator',
  { id: 'eyedropper', icon: 'eyedropper', label: 'Eyedropper Tool', key: 'I' },
  { id: 'brush', icon: 'brush', label: 'Brush Tool', key: 'B' },
  { id: 'eraser', icon: 'eraser', label: 'Eraser Tool', key: 'E' },
  { id: 'bucket', icon: 'bucket', label: 'Paint Bucket Tool (fills the selection)', key: 'G' },
  'separator',
  { id: 'hand', icon: 'hand', label: 'Hand Tool', key: 'H' },
  { id: 'zoom', icon: 'zoom', label: 'Zoom Tool', key: 'Z' },
]

export function Toolbar() {
  const tool = useApp((s) => s.tool)
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  return (
    <aside className="toolbar">
      <div className="toolbar-grip" />
      {TOOLS.map((t, i) =>
        t === 'separator' ? (
          <div key={i} className="tool-separator" />
        ) : (
          <button key={t.id} className={tool === t.id ? 'tool active' : 'tool'} title={`${t.label} (${t.key})`} aria-label={t.label} onPointerDown={() => actions.setTool(t.id)}>
            <Icon name={t.icon} size={17} />
          </button>
        ),
      )}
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
    </aside>
  )
}

export function OptionsBar() {
  const tool = useApp((s) => s.tool)
  const brush = useApp((s) => (s.tool === 'eraser' ? s.eraser : s.brush))
  const doc = useDoc()
  const icon = TOOLS.find((t) => t !== 'separator' && t.id === tool) as { icon: IconName } | undefined
  return (
    <div className="options-bar">
      <span className="options-tool">
        {icon ? <Icon name={icon.icon} size={16} /> : null}
        <Icon name="chevronDown" size={10} />
      </span>
      <span className="options-divider" />
      {tool === 'brush' || tool === 'eraser' ? (
        <>
          <span className="brush-preview" title="Brush preset">
            <span style={{ width: Math.min(22, Math.max(4, brush.size / 4)), height: Math.min(22, Math.max(4, brush.size / 4)), opacity: 0.4 + brush.hardness * 0.6 }} />
            <span className="mono">{brush.size}</span>
          </span>
          <Field label="Size:">
            <Slider value={brush.size} min={1} max={500} format={(v) => `${v} px`} onChange={(v) => actions.adjustBrush({ size: v })} width={110} />
          </Field>
          <Field label="Hardness:">
            <Slider value={Math.round(brush.hardness * 100)} min={0} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ hardness: v / 100 })} width={90} />
          </Field>
          <span className="options-divider" />
          <Field label="Opacity:">
            <Slider value={Math.round(brush.opacity * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ opacity: v / 100 })} width={90} />
          </Field>
          <Field label="Flow:">
            <Slider value={Math.round(brush.flow * 100)} min={1} max={100} format={(v) => `${v}%`} onChange={(v) => actions.adjustBrush({ flow: v / 100 })} width={90} />
          </Field>
          <span className="options-note muted" title="Platform gap G4: no tablet pressure on this runtime">
            Pressure: n/a
          </span>
        </>
      ) : null}
      {tool === 'move' ? (
        <>
          <span className="muted">Auto-Select: off</span>
          <span className="options-divider" />
          <span className="muted">Drag to move the active layer · Shift constrains</span>
        </>
      ) : null}
      {tool === 'marquee' ? (
        <>
          <span className="muted">Feather: 0 px</span>
          <span className="options-divider" />
          <span className="muted">Style: Normal · Shift for square</span>
          {doc?.selection ? <span className="muted">{`  ${doc.selection.w} × ${doc.selection.h} px`}</span> : null}
        </>
      ) : null}
      {tool === 'bucket' ? <span className="muted">Fills the selection (or the whole layer) with the foreground colour · flood fill comes later</span> : null}
      {tool === 'eyedropper' ? <span className="muted">Sample: All Layers · Point Sample</span> : null}
      {tool === 'zoom' ? <span className="muted">Click to zoom in · ⌥-click to zoom out · ⌘0 fit</span> : null}
      {tool === 'hand' ? <span className="muted">Drag to scroll · or hold Space with any tool</span> : null}
    </div>
  )
}

const PRESETS: ReadonlyArray<{ label: string; w: number; h: number }> = [
  { label: 'Default Photoshop Size', w: 1920, h: 1080 },
  { label: 'Square 2048', w: 2048, h: 2048 },
  { label: '4K UHD', w: 3840, h: 2160 },
  { label: 'Large 4096', w: 4096, h: 4096 },
  { label: 'Small 800 × 600', w: 800, h: 600 },
]

export function NewDocumentDialog() {
  const [name, setName] = useState(actions.nextUntitled())
  const [w, setW] = useState(1920)
  const [h, setH] = useState(1080)
  const [bg, setBg] = useState<'white' | 'transparent'>('white')
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">New Document</div>
        <div className="dialog-body">
          <div className="preset-list">
            {PRESETS.map((p) => (
              <div
                key={p.label}
                className={p.w === w && p.h === h ? 'preset active' : 'preset'}
                onPointerUp={() => {
                  setW(p.w)
                  setH(p.h)
                }}
              >
                <span>{p.label}</span>
                <span className="muted">
                  {p.w} × {p.h}
                </span>
              </div>
            ))}
          </div>
          <div className="dialog-form">
            <Field label="Name">
              <input value={name} onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
            </Field>
            <Field label="Width">
              <input value={String(w)} onChange={(e) => setW(Number(e.target.value.replace(/\D/g, '')) || 0)} onKeyDown={(e) => e.stopPropagation()} />
            </Field>
            <Field label="Height">
              <input value={String(h)} onChange={(e) => setH(Number(e.target.value.replace(/\D/g, '')) || 0)} onKeyDown={(e) => e.stopPropagation()} />
            </Field>
            <Field label="Background">
              <span className="segmented">
                <span className={bg === 'white' ? 'active' : ''} onPointerUp={() => setBg('white')}>
                  White
                </span>
                <span className={bg === 'transparent' ? 'active' : ''} onPointerUp={() => setBg('transparent')}>
                  Transparent
                </span>
              </span>
            </Field>
          </div>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={() => store.set({ dialog: null })}>Close</button>
          <button className="primary" disabled={w < 1 || h < 1 || w > 8192 || h > 8192} onPointerUp={() => void actions.newDocument(name, w, h, bg)}>
            Create
          </button>
        </div>
      </div>
    </div>
  )
}

export function AboutDialog() {
  const engine = useApp((s) => s.engine)
  const backend = useApp((s) => s.backend)
  return (
    <div className="dialog-backdrop" onPointerUp={() => store.set({ dialog: null })}>
      <div className="dialog small">
        <div className="dialog-title">Dopame PS</div>
        <div className="dialog-body column">
          <span>Milestone 1 · ARCH-EDIT-001 v1.2.2</span>
          <span className="muted">GPU: {engine?.info.adapter ?? 'none'}</span>
          <span className="muted">Backend: {backend?.runtime ?? '—'}</span>
          <span className="muted">Worker: {backend?.worker ?? '—'}</span>
          <span className="muted">Agent gateway: entry kept, disabled (OS agent interface not exposed)</span>
        </div>
      </div>
    </div>
  )
}

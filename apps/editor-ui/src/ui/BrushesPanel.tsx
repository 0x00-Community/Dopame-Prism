import { useState } from 'react'
import * as actions from '../core/actions.ts'
import { BUILT_IN_PRESETS, matches, type BrushPreset } from '../core/brushPresets.ts'
import { store, useApp } from '../core/store.ts'
import { BrushStroke, tipPixels } from './brushStroke.tsx'
import { close, useEnter } from './dialogs/frame.tsx'
import { Check, Icon, ImageCanvas } from './widgets.tsx'

const ROW_STROKE_W = 104
const ROW_H = 26

function PresetRow({ preset, active }: { preset: BrushPreset; active: boolean }) {
  const fg = useApp((s) => s.fg)
  const bg = useApp((s) => s.bg)
  return (
    <div
      className={active ? 'brush-preset active' : 'brush-preset'}
      role="option"
      aria-selected={active}
      aria-label={preset.name}
      title={`${preset.name} (${preset.settings.size} px)`}
      onPointerUp={() => actions.applyBrushPreset(preset)}
    >
      <span className="brush-preset-tip">
        <ImageCanvas width={22} height={22} data={tipPixels(22, preset.settings)} />
        <span className="brush-preset-size">{preset.settings.size}</span>
      </span>
      <BrushStroke settings={preset.settings} width={ROW_STROKE_W} height={ROW_H} maxSize={10} fg={fg} bg={bg} className="brush-preset-stroke" />
      <span className="brush-preset-name">{preset.name}</span>
    </div>
  )
}

export function BrushPresetList({ height }: { height: number }) {
  const key = useApp((s) => (s.tool === 'eraser' || s.tool === 'backgroundEraser' ? 'eraser' : 'brush'))
  const current = useApp((s) => s[key])
  const user = useApp((s) => s.userBrushes)
  const [query, setQuery] = useState('')
  const [folded, setFolded] = useState<ReadonlySet<string>>(new Set())
  const all = [...BUILT_IN_PRESETS, ...user]
  const q = query.trim().toLowerCase()
  const shown = q ? all.filter((p) => p.name.toLowerCase().includes(q)) : all
  const groups = [...new Set(shown.map((p) => p.group))]
  return (
    <div className="brush-presets">
      <input
        className="brush-preset-search"
        placeholder="Search Brushes"
        aria-label="Search brushes"
        value={query}
        onChange={(e) => setQuery(e.target.value)}
      />
      <div className="brush-preset-list" role="listbox" aria-label="Brush presets" style={{ maxHeight: height }}>
        {groups.map((g) => (
          <div key={g} className="brush-preset-group">
            <div
              className="brush-preset-folder"
              role="button"
              aria-expanded={!folded.has(g)}
              onPointerUp={() => setFolded((f) => (f.has(g) ? new Set([...f].filter((x) => x !== g)) : new Set([...f, g])))}
            >
              <Icon name={folded.has(g) ? 'chevronRight' : 'chevronDown'} size={10} />
              <Icon name="folder" size={12} />
              {g}
            </div>
            {folded.has(g) ? null : shown.filter((p) => p.group === g).map((p) => <PresetRow key={p.id} preset={p} active={matches(p, current)} />)}
          </div>
        ))}
        {shown.length === 0 ? <div className="muted brush-preset-empty">No brushes match “{query}”.</div> : null}
      </div>
    </div>
  )
}

export function BrushesPage() {
  const key = useApp((s) => (s.tool === 'eraser' || s.tool === 'backgroundEraser' ? 'eraser' : 'brush'))
  const current = useApp((s) => s[key])
  const user = useApp((s) => s.userBrushes)
  const chosen = user.find((p) => matches(p, current))
  return (
    <div className="brushes-page">
      <BrushPresetList height={300} />
      <div className="brushes-footer">
        <button className="icon-button" title="Create a new brush preset" aria-label="New brush preset" onClick={() => store.set({ dialog: 'newBrushPreset' })}>
          <Icon name="plus" size={14} />
        </button>
        <button
          className="icon-button"
          title={chosen ? `Delete “${chosen.name}”` : 'Select one of your brushes to delete it'}
          aria-label="Delete brush preset"
          disabled={!chosen}
          onClick={() => chosen && actions.deleteBrushPreset(chosen.id)}
        >
          <Icon name="trash" size={14} />
        </button>
      </div>
    </div>
  )
}

export function NewBrushPresetDialog() {
  const user = useApp((s) => s.userBrushes)
  const [name, setName] = useState(`Brush ${user.length + 1}`)
  const [size, setSize] = useState(true)
  const valid = name.trim().length > 0
  const ok = () => {
    if (!valid) return
    close()
    actions.saveBrushPreset(name.trim(), size)
  }
  useEnter(ok)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">New Brush</div>
        <div className="dialog-body column">
          <label className="dialog-form">
            <span>Name:</span>
            <input autoFocus aria-label="Name" value={name} onChange={(e) => setName(e.target.value)} onFocus={(e) => e.currentTarget.select()} />
          </label>
          <Check label="Capture Brush Size in Preset" checked={size} onChange={setSize} />
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" disabled={!valid} onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

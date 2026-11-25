import { useEffect, useRef } from 'react'
import { LAYER_COLORS } from '../../model/types.ts'
import { filterActive } from '../../model/layerTree.ts'
import { store, useApp, type LayerFilter, type LayerFilterKind } from '../../state/store.ts'
import { Dropdown, Icon, type IconName } from '../widgets/widgets.tsx'

const KINDS: readonly { id: LayerFilterKind; icon: IconName; label: string }[] = [
  { id: 'pixel', icon: 'image', label: 'Filter for pixel layers' },
  { id: 'adjustment', icon: 'adjust', label: 'Filter for adjustment layers' },
  { id: 'type', icon: 'type', label: 'Filter for type layers' },
  { id: 'shape', icon: 'shapes', label: 'Filter for shape layers' },
  { id: 'smart', icon: 'copy', label: 'Filter for smart objects' },
]

const MODES: readonly { id: LayerFilter['mode']; label: string }[] = [
  { id: 'kind', label: 'Kind' },
  { id: 'name', label: 'Name' },
  { id: 'selected', label: 'Selected' },
  { id: 'color', label: 'Color' },
]

export function setLayerFilter(patch: Partial<LayerFilter>): void {
  store.set((s) => ({ layerFilter: { ...s.layerFilter, ...patch } }))
}

export function LayerFilterBar() {
  const f = useApp((s) => s.layerFilter)
  const focus = useApp((s) => s.layerFilterFocus)
  const input = useRef<HTMLInputElement>(null)
  useEffect(() => {
    if (focus && f.mode === 'name') {
      input.current?.focus()
      input.current?.select()
    }
  }, [focus, f.mode])
  const toggleKind = (k: LayerFilterKind) => setLayerFilter({ kinds: f.kinds.includes(k) ? f.kinds.filter((x) => x !== k) : [...f.kinds, k], on: true })
  const active = filterActive(f)
  return (
    <div className="layers-filter">
      <Dropdown<LayerFilter['mode']> value={f.mode} options={MODES} width={84} onChange={(mode) => setLayerFilter({ mode, on: true })} />
      {f.mode === 'kind'
        ? KINDS.map((k) => (
            <button
              key={k.id}
              className={f.kinds.includes(k.id) ? 'layers-filter-kind on' : 'layers-filter-kind'}
              aria-pressed={f.kinds.includes(k.id)}
              aria-label={k.label}
              title={k.label}
              onClick={() => toggleKind(k.id)}
            >
              <Icon name={k.icon} size={14} />
            </button>
          ))
        : null}
      {f.mode === 'name' ? (
        <input
          ref={input}
          className="layers-filter-name"
          aria-label="Filter by layer name"
          placeholder="Layer name"
          value={f.name}
          onChange={(e) => setLayerFilter({ name: e.target.value, on: true })}
          onKeyDown={(e) => {
            e.stopPropagation()
            if (e.key === 'Escape') (e.target as HTMLInputElement).blur()
          }}
          onBlur={() => store.set({ layerFilterFocus: false })}
        />
      ) : null}
      {f.mode === 'selected' ? <span className="muted layers-filter-note">Selected layers</span> : null}
      {f.mode === 'color' ? (
        <Dropdown<string> value={f.color ?? 'red'} options={LAYER_COLORS.map((c) => ({ id: c.id, label: c.label }))} width={100} onChange={(color) => setLayerFilter({ color, on: true })} />
      ) : null}
      <span className="grow" />
      <button
        className={f.on ? 'layers-filter-switch on' : 'layers-filter-switch'}
        role="switch"
        aria-checked={f.on}
        aria-label="Turn layer filtering on or off"
        title={active ? 'Layer filtering is on' : 'Turn layer filtering on or off'}
        onClick={() => setLayerFilter({ on: !f.on })}
      />
    </div>
  )
}

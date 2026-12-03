import * as actions from '../../actions/index.ts'
import { store } from '../../state/store.ts'
import { STYLE_PAGES, type EffectKey } from '../../model/styles.ts'
import type { LayerNode } from '../../model/types.ts'
import { Icon } from '../widgets/widgets.tsx'

export function EffectRows({ node, depth }: { node: LayerNode; depth: number }) {
  const style = node.style
  const indent = <span className="layer-indent" style={{ width: depth * 18 + 30 }} />
  const pages = STYLE_PAGES.filter((p) => p.id !== 'blending' && style?.[p.id as EffectKey]?.enabled)
  const shown = !node.effects_hidden
  return (
    <>
      <div className="layer-row effect-row header">
        <span className="layer-eye" role="checkbox" aria-checked={shown} aria-label="Show effects" title="Show or hide all effects of this layer" onPointerDown={() => actions.setEffectsVisible(node.id, !shown)}>
          {shown ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
        </span>
        {indent}
        <span className="layer-name">Effects</span>
      </div>
      {pages.map((p) => (
        <div
          key={p.id}
          className={shown ? 'layer-row effect-row' : 'layer-row effect-row off'}
          onDoubleClick={() => {
            store.doc?.setActive(node.id)
            actions.openLayerStyle(p.id)
          }}
        >
          <span className="layer-eye" />
          {indent}
          <span className="smart-filter-indent" />
          <span className="layer-name">{p.label}</span>
        </div>
      ))}
    </>
  )
}

export function SmartFilterRows({ node, depth, open }: { node: LayerNode; depth: number; open: (index: number, enabled: boolean, x: number, y: number) => void }) {
  const filters = node.smart?.filters ?? []
  const anyOn = filters.some((f) => f.enabled)
  const indent = <span className="layer-indent" style={{ width: depth * 18 + 30 }} />
  return (
    <>
      <div
        className="layer-row smart-filter-row header"
        onContextMenu={(e) => {
          e.preventDefault()
          open(-1, anyOn, e.clientX, e.clientY)
        }}
      >
        <span className="layer-eye" title="Show or hide all smart filters" onPointerDown={() => actions.setSmartFilter(node.id, -1, !anyOn)}>
          {anyOn ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
        </span>
        {indent}
        <span className="smart-filter-mask" />
        <span className="layer-name">Smart Filters</span>
      </div>
      {filters
        .map((f, index) => ({ f, index }))
        .reverse()
        .map(({ f, index }) => (
          <div
            key={index}
            className={f.enabled ? 'layer-row smart-filter-row' : 'layer-row smart-filter-row off'}
            onDoubleClick={() => actions.editSmartFilter(node.id, index)}
            onContextMenu={(e) => {
              e.preventDefault()
              open(index, f.enabled, e.clientX, e.clientY)
            }}
          >
            <span className="layer-eye" title="Show or hide this smart filter" onPointerDown={() => actions.setSmartFilter(node.id, index, !f.enabled)}>
              {f.enabled ? <Icon name="eye" size={14} /> : <span className="eye-off" />}
            </span>
            {indent}
            <span className="smart-filter-indent" />
            <span className="layer-name">{actions.filterLabel(f.args.kind)}</span>
            {(f.blend ?? 'normal') !== 'normal' || (f.opacity ?? 1) < 1 ? <span className="layer-badge">{`${Math.round((f.opacity ?? 1) * 100)}%`}</span> : null}
            <span
              className="smart-filter-blend"
              role="button"
              aria-label={`Blending options for ${actions.filterLabel(f.args.kind)}`}
              title="Double-click to edit the filter blending options"
              onDoubleClick={(e) => {
                e.stopPropagation()
                actions.openSmartFilterBlending(node.id, index)
              }}
            >
              <Icon name="sliders" size={12} />
            </span>
          </div>
        ))}
    </>
  )
}

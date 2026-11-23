import * as actions from '../core/actions.ts'
import { useApp, useDoc } from '../core/store.ts'
import { Icon, Panel } from './widgets.tsx'

function CompsPage() {
  const doc = useDoc()
  const active = useApp((s) => s.activeComp)
  if (!doc) return <div className="empty">No document</div>
  const comps = doc.snapshot.comps ?? []
  const current = active !== null && active < comps.length ? active : null
  const step = (delta: number) => {
    if (comps.length === 0) return
    const next = current === null ? (delta > 0 ? 0 : comps.length - 1) : (current + delta + comps.length) % comps.length
    actions.applyLayerComp(next)
  }
  return (
    <div className="comps-page">
      <div className="comps-list">
        <div className={current === null ? 'comp-row active' : 'comp-row'}>
          <span className="comp-mark">{current === null ? <Icon name="check" size={12} /> : null}</span>
          <span>Last Document State</span>
        </div>
        {comps.map((c, i) => (
          <div key={i} className={current === i ? 'comp-row active' : 'comp-row'} onPointerUp={() => actions.applyLayerComp(i)}>
            <span className="comp-mark">{current === i ? <Icon name="check" size={12} /> : null}</span>
            <span>{c.name}</span>
          </div>
        ))}
      </div>
      <footer className="panel-footer">
        <button title="Apply previous selected layer comp" aria-label="Previous layer comp" disabled={comps.length === 0} onPointerUp={() => step(-1)}>
          <Icon name="chevronUp" size={15} />
        </button>
        <button title="Apply next selected layer comp" aria-label="Next layer comp" disabled={comps.length === 0} onPointerUp={() => step(1)}>
          <Icon name="chevronDown" size={15} />
        </button>
        <button
          title="Update layer comp"
          aria-label="Update layer comp"
          disabled={current === null}
          onPointerUp={() => current !== null && actions.updateLayerComp(current)}
        >
          <Icon name="redo" size={15} />
        </button>
        <button title="Create new layer comp" aria-label="Create new layer comp" onPointerUp={() => actions.newLayerComp()}>
          <Icon name="plus" size={15} />
        </button>
        <button
          title="Delete layer comp"
          aria-label="Delete layer comp"
          disabled={current === null}
          onPointerUp={() => current !== null && actions.deleteLayerComp(current)}
        >
          <Icon name="trash" size={15} />
        </button>
      </footer>
    </div>
  )
}

export function LayerCompsPanel() {
  return <Panel id="comps" tabs={['Layer Comps']} pages={[<CompsPage key="c" />]} />
}

import { useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp } from '../../state/store.ts'
import { Icon, Panel } from '../widgets/widgets.tsx'

const HEADS: Readonly<Record<string, string>> = {
  label: 'Label',
  time: 'Date and Time',
  document: 'Document',
  source: 'Source',
  scale: 'Scale',
  count: 'Count',
  area: 'Area',
  perimeter: 'Perimeter',
  length: 'Length',
  angle: 'Angle',
  width: 'Width',
  height: 'Height',
  gray: 'Gray Value (Mean)',
}

function MeasurePage() {
  const rows = useApp((s) => s.measurements)
  const [picked, setPicked] = useState<ReadonlySet<number>>(new Set())
  const cols = actions.measurementColumns()
  return (
    <div className="measure-page">
      <div className="measure-table" role="grid" aria-label="Measurement Log">
        <div className="measure-row head" role="row">
          {cols.map((c) => (
            <span key={c} role="columnheader">
              {HEADS[c]}
            </span>
          ))}
        </div>
        {rows.map((r, i) => (
          <div
            key={i}
            role="row"
            aria-selected={picked.has(i)}
            className={picked.has(i) ? 'measure-row picked' : 'measure-row'}
            onPointerDown={(e) => {
              const next = new Set(e.shiftKey || e.metaKey ? picked : [])
              if (next.has(i)) next.delete(i)
              else next.add(i)
              setPicked(next)
            }}
          >
            {cols.map((c) => (
              <span key={c} role="gridcell">
                {r[c] === undefined ? '' : String(r[c])}
              </span>
            ))}
          </div>
        ))}
        {rows.length ? null : <div className="empty">Choose Image ▸ Analysis ▸ Record Measurements (⇧⌘M)</div>}
      </div>
      <footer className="panel-footer measure-footer">
        <button className="small" onClick={() => actions.recordMeasurements()}>
          Record Measurements
        </button>
        <span className="grow" />
        <button className="small" disabled={!rows.length} onClick={() => actions.exportMeasurements()}>
          Export…
        </button>
        <button
          title="Delete the selected measurements"
          aria-label="Delete measurements"
          disabled={!picked.size}
          onClick={() => {
            actions.deleteMeasurements([...picked])
            setPicked(new Set())
          }}
        >
          <Icon name="trash" size={14} />
        </button>
      </footer>
    </div>
  )
}

export function MeasurementPanel() {
  return <Panel id="measure" tabs={['Measurement Log']} pages={[<MeasurePage key="m" />]} />
}

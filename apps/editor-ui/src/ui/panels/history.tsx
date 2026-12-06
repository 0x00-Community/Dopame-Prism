import { useEffect, useRef } from 'react'
import { ActionsPage } from './actions.tsx'
import * as actions from '../../actions/index.ts'
import { useDoc } from '../../state/store.ts'
import { historyMemoryLine } from '../../model/memory.ts'
import { precisionSummary } from '../../model/precision.ts'
import { Icon, Panel } from '../widgets/widgets.tsx'

export function HistoryPanel() {
  const doc = useDoc()
  const listRef = useRef<HTMLDivElement>(null)
  useEffect(() => {
    const list = listRef.current
    const row = list?.querySelector('.history-row.active')
    if (!list || !row) return
    const outer = list.getBoundingClientRect()
    const inner = row.getBoundingClientRect()
    if (inner.bottom > outer.bottom) list.scrollTop += inner.bottom - outer.bottom
    else if (inner.top < outer.top) list.scrollTop -= outer.top - inner.top
  }, [doc?.version, doc?.historyView.cursor])
  if (!doc) return <Panel id="history" tabs={['History', 'Actions']} pages={[<div key="none" className="empty">No document</div>, <ActionsPage key="actions" />]} grow />
  const step = (target: number) => actions.stepHistory(target)
  const source = (i: number, snapshot = false) => {
    const on = snapshot ? doc.historySnapshotSource === i : doc.historySnapshotSource === null && doc.historySource === i
    return (
      <span
        className={on ? 'history-source on' : 'history-source'}
        title="Sets the source for the history brush"
        onClick={(e) => {
          e.stopPropagation()
          void actions.setHistorySource(doc, snapshot ? { snapshot: i } : { step: i })
        }}
      >
        {on ? <Icon name="brush" size={11} /> : null}
      </span>
    )
  }
  const page = (
    <div className="history-list" ref={listRef}>
        <div className={doc.historyView.cursor === 0 ? 'history-row snapshot active' : 'history-row snapshot'} onClick={() => void step(0)}>
          {source(0)}
          <Icon name="image" size={13} />
          <span>{doc.snapshot.name}</span>
          <PrecisionBadge summary={precisionSummary(doc.historyBasePrecision)} />
        </div>
        {doc.snapshots.map((s) => (
          <div
            key={`snap${s.index}`}
            className="history-row snapshot"
            title="Click to return to this snapshot (a new step)"
            onClick={() => actions.restoreSnapshot(s.index, s.name)}
          >
            {source(s.index, true)}
            <Icon name="image" size={13} />
            <span>{s.name}</span>
          </div>
        ))}
        {doc.historyView.entries.map((entry, i) => (
          <div
            key={entry.transaction_id + i}
            className={['history-row', i + 1 === doc.historyView.cursor ? 'active' : '', i + 1 > doc.historyView.cursor ? 'undone' : ''].join(' ')}
            onClick={() => void step(i + 1)}
          >
            {source(i + 1)}
            <Icon name={entry.origin === 'agent' ? 'sparkles' : 'history'} size={13} />
            <span>{entry.label || 'Edit'}</span>
            <PrecisionBadge summary={precisionSummary(entry.precision)} />
          </div>
        ))}
    </div>
  )
  const withFooter = (
    <div className="history-page">
      {page}
      <footer className="panel-footer">
        <button title="Create new snapshot" aria-label="Create new snapshot" onClick={() => void doc.takeSnapshot()}>
          <Icon name="camera" size={15} />
        </button>
      </footer>
    </div>
  )
  const menu = [
    { label: 'Step Forward', run: actions.redo },
    { label: 'Step Backward', run: actions.undo },
    { label: 'Toggle Last State', run: actions.toggleLastState },
    'separator' as const,
    { label: 'New Snapshot', run: () => void doc.takeSnapshot() },
    ...(doc.historyMemory ? ['separator' as const, { label: historyMemoryLine(doc.historyMemory), disabled: true }] : []),
  ]
  return <Panel id="history" tabs={['History', 'Actions']} pages={[withFooter, <ActionsPage key="actions" />]} grow menu={menu} />
}

function PrecisionBadge({ summary }: { summary: string | null }) {
  if (!summary) return null
  return (
    <span className="precision-badge" title={summary}>
      8-bit
    </span>
  )
}

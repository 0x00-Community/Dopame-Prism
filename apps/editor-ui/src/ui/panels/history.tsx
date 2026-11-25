import { useEffect, useRef } from 'react'
import { ActionsPage } from './actions.tsx'
import * as actions from '../../actions/index.ts'
import { guarded } from '../../actions/internal.ts'
import { op } from '../../model/ops.ts'
import { useDoc } from '../../state/store.ts'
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
  const source = (i: number) => (
    <span
      className={doc.historySource === i ? 'history-source on' : 'history-source'}
      title="Sets the source for the history brush"
      onClick={(e) => {
        e.stopPropagation()
        doc.historySource = i
        doc.changed()
      }}
    >
      {doc.historySource === i ? <Icon name="brush" size={11} /> : null}
    </span>
  )
  const page = (
    <div className="history-list" ref={listRef}>
        <div className={doc.historyView.cursor === 0 ? 'history-row snapshot active' : 'history-row snapshot'} onClick={() => void step(0)}>
          {source(0)}
          <Icon name="image" size={13} />
          <span>{doc.snapshot.name}</span>
        </div>
        {doc.snapshots.map((s) => (
          <div
            key={`snap${s.index}`}
            className="history-row snapshot"
            title="Click to return to this snapshot (a new step)"
            onClick={() => void guarded(() => doc.commit(s.name, [op('history.snapshot.restore', '', { index: s.index })]))}
          >
            <span className="history-source" />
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
  ]
  return <Panel id="history" tabs={['History', 'Actions']} pages={[withFooter, <ActionsPage key="actions" />]} grow menu={menu} />
}

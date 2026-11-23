import { useEffect, useRef } from 'react'
import { ActionsPage } from '../actionsPanel.tsx'
import { useDoc } from '../../core/store.ts'
import { Icon, Panel } from '../widgets.tsx'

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
  }, [doc?.version, doc?.historyCursor])
  if (!doc) return <Panel id="history" tabs={['History', 'Actions']} pages={[<div key="none" className="empty">No document</div>, <ActionsPage key="actions" />]} grow />
  const step = async (target: number) => {
    while (doc.historyCursor > target) if (!(await doc.undo())) break
    while (doc.historyCursor < target) if (!(await doc.redo())) break
  }
  // The left column sets the History Brush's source, as in Photoshop.
  const source = (i: number) => (
    <span
      className={doc.historySource === i ? 'history-source on' : 'history-source'}
      title="Sets the source for the history brush"
      onPointerUp={(e) => {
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
        <div className={doc.historyCursor === 0 ? 'history-row snapshot active' : 'history-row snapshot'} onPointerUp={() => void step(0)}>
          {source(0)}
          <Icon name="image" size={13} />
          <span>{doc.snapshot.name}</span>
        </div>
        {doc.history.map((entry, i) => (
          <div
            key={entry.transaction_id + i}
            className={['history-row', i + 1 === doc.historyCursor ? 'active' : '', i + 1 > doc.historyCursor ? 'undone' : ''].join(' ')}
            onPointerUp={() => void step(i + 1)}
          >
            {source(i + 1)}
            <Icon name={entry.origin === 'agent' ? 'sparkles' : 'history'} size={13} />
            <span>{entry.label || 'Edit'}</span>
          </div>
        ))}
    </div>
  )
  return <Panel id="history" tabs={['History', 'Actions']} pages={[page, <ActionsPage key="actions" />]} grow />
}

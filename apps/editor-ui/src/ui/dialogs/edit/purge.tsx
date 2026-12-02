import * as actions from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { formatBytes, sumHistoryMemory, type HistoryMemory } from '../../../model/memory.ts'
import { DialogFrame } from '../frame.tsx'

const WHAT = { clipboard: 'the clipboard', histories: 'the history of every open document', all: 'the clipboard and the history of every open document' } as const

export function PurgeDialog() {
  const kind = useApp((s) => s.purgeKind)
  const docs = useApp((s) => s.docs)
  const memories = docs.map((d) => d.historyMemory).filter((m): m is HistoryMemory => m !== null)
  const held = sumHistoryMemory(memories)
  const ok = () => {
    store.set({ dialog: null })
    actions.purge(kind)
  }
  return (
    <DialogFrame title="Dopame Prism" label="Purge" alert body="dialog-body" buttons={{ ok }}>
      <p>This will purge {WHAT[kind]}.</p>
      {kind !== 'clipboard' && memories.length > 0 ? (
        <p className="muted">
          History holds {formatBytes(held.history)} in {docs.length} document{docs.length === 1 ? '' : 's'}
          {held.snapshots > 0 ? `; snapshots keep ${formatBytes(held.snapshots)} and stay` : ''}.
        </p>
      ) : null}
      <p className="muted">This cannot be undone. Continue?</p>
    </DialogFrame>
  )
}

import { useEffect, useRef, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useApp, useDoc } from '../../state/store.ts'
import { Icon, Panel } from '../widgets/widgets.tsx'

function NotesPage() {
  const doc = useDoc()
  const selected = useApp((s) => s.noteSelected)
  const notes = doc?.snapshot.annotations?.notes ?? []
  const index = selected !== null && selected < notes.length ? selected : null
  const note = index !== null ? notes[index] : undefined
  const [draft, setDraft] = useState(note?.text ?? '')
  const pending = useRef<{ index: number; text: string } | null>(null)
  const flush = () => {
    const p = pending.current
    pending.current = null
    if (p) actions.annotations.setNoteText(p.index, p.text)
  }
  useEffect(() => {
    setDraft(note?.text ?? '')
    return flush
  }, [index, note?.text])
  if (!doc) return <div className="empty">No document</div>
  const step = (delta: number) => {
    if (!notes.length) return
    const next = index === null ? 0 : (index + delta + notes.length) % notes.length
    actions.annotations.selectNote(next)
  }
  return (
    <div className="notes-page">
      <textarea
        className="notes-text"
        aria-label="Note text"
        placeholder={index !== null ? 'Type the note' : notes.length ? 'Select a note on the canvas' : 'Click the canvas with the Note tool to add a note'}
        disabled={index === null}
        value={draft}
        onChange={(e) => {
          setDraft(e.target.value)
          if (index !== null) pending.current = { index, text: e.target.value }
        }}
        onBlur={flush}
        onKeyDown={(e) => e.stopPropagation()}
      />
      <footer className="panel-footer notes-footer">
        <button title="Previous note" aria-label="Previous note" disabled={notes.length < 2} onClick={() => step(-1)}>
          <Icon name="chevronUp" size={14} />
        </button>
        <button title="Next note" aria-label="Next note" disabled={notes.length < 2} onClick={() => step(1)}>
          <Icon name="chevronDown" size={14} />
        </button>
        <span className="muted notes-count">{notes.length ? `${index === null ? '–' : index + 1} of ${notes.length}` : 'No notes'}</span>
        <span className="grow" />
        <button title="Delete note" aria-label="Delete note" disabled={index === null} onClick={() => index !== null && actions.annotations.deleteNote(index)}>
          <Icon name="trash" size={14} />
        </button>
      </footer>
    </div>
  )
}

export function NotesPanel() {
  return <Panel id="notes" tabs={['Notes']} pages={[<NotesPage key="notes" />]} />
}

import * as actions from '../../../actions/index.ts'
import { useApp } from '../../../state/store.ts'
import type { SavePrecheckPrompt } from '../../../state/slices/dialogs.ts'
import { DialogFrame } from '../frame.tsx'

function Items({ title, items }: { title: string; items: readonly string[] }) {
  if (items.length === 0) return null
  return (
    <div className="compat-section">
      <span className="muted">{title}</span>
      <ul className="compat-list">
        {items.map((item, i) => (
          <li key={i}>{item}</li>
        ))}
      </ul>
    </div>
  )
}

function saveLead({ file, label, replaces }: SavePrecheckPrompt): string {
  if (replaces === 'yes') return `Saving replaces “${file}”, the file this document was opened from. The ${label} file will not keep everything the original has:`
  if (replaces === 'maybe') return `“${file}” has the name of the file this document was opened from. If it is that file, saving replaces it, and the ${label} file will not keep everything the original has:`
  return `Saving writes “${file}”. Some parts of the document cannot be stored in the ${label} file:`
}

function copyLead({ file, label, replaces, precheck: p }: SavePrecheckPrompt): string {
  const listed = p.unverified.length + p.degraded.length + p.lost.length > 0
  const tail = listed ? ` The ${label} copy will not keep everything:` : ''
  if (replaces === 'yes') return `“${file}” is this document’s own file. Writing this ${label} copy replaces it; the document stays open with its unsaved changes.${tail}`
  if (replaces === 'maybe') return `“${file}” has the name of this document’s own file. If it is that file, writing this ${label} copy replaces it; the document stays open with its unsaved changes.${tail}`
  return `Writing “${file}” as ${label}. Some parts of the document cannot be stored in it:`
}

export function SavePrecheckDialog() {
  const prompt = useApp((s) => s.savePrecheck)
  if (!prompt) return null
  const { precheck: p, file, label, replaces, kind } = prompt
  const save = kind === 'save'
  const other = save ? 'Save a Copy…' : 'Choose Another Name…'
  const title = !save && replaces !== 'no' ? `Replace “${file}”?` : `${label} Compatibility`
  return (
    <DialogFrame
      title={title}
      label={`Before saving ${file}`}
      buttons={{ ok: { label: replaces === 'no' ? 'Save' : 'Replace', run: () => actions.answerSavePrecheck('save') }, cancel: () => actions.answerSavePrecheck('cancel'), more: [{ label: other, run: () => actions.answerSavePrecheck('copy') }] }}
    >
      <span>{save ? saveLead(prompt) : copyLead(prompt)}</span>
      <Items title="Changed when it was opened (the original still has these)" items={p.unverified} />
      <Items title="Changed in this save" items={p.degraded} />
      <Items title="Not kept" items={p.lost} />
      <span className="muted">
        {save
          ? `Nothing has been written yet. Save a Copy writes this same file under another name and leaves ${replaces === 'no' ? `“${file}”` : 'the original'} as it is.`
          : `Nothing has been written yet. ${other.replace('…', '')} writes this same ${label} file elsewhere and leaves “${file}” as it is.`}
      </span>
    </DialogFrame>
  )
}

import * as actions from '../../../actions/index.ts'
import { useApp } from '../../../state/store.ts'
import { formatLabel } from '../../../formats/fileNames.ts'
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

export function SavePrecheckDialog() {
  const prompt = useApp((s) => s.savePrecheck)
  if (!prompt) return null
  const { precheck: p, file, format, replaces } = prompt
  const label = formatLabel(format)
  const lead =
    replaces === 'yes'
      ? `Saving replaces “${file}”, the file this document was opened from. The ${label} file will not keep everything the original has:`
      : replaces === 'maybe'
        ? `“${file}” has the name of the file this document was opened from. If it is that file, saving replaces it, and the ${label} file will not keep everything the original has:`
        : `Saving writes “${file}”. Some parts of the document cannot be stored in the ${label} file:`
  return (
    <DialogFrame
      title={`${label} Compatibility`}
      label={`Before saving ${file}`}
      buttons={{ ok: { label: replaces === 'no' ? 'Save' : 'Replace', run: () => actions.answerSavePrecheck('save') }, cancel: () => actions.answerSavePrecheck('cancel'), more: [{ label: 'Save a Copy…', run: () => actions.answerSavePrecheck('copy') }] }}
    >
      <span>{lead}</span>
      <Items title="Changed when it was opened (the original still has these)" items={p.unverified} />
      <Items title="Changed in this save" items={p.degraded} />
      <Items title="Not kept" items={p.lost} />
      <span className="muted">Nothing has been written yet. Save a Copy writes this same file under another name and leaves {replaces === 'no' ? `“${file}”` : 'the original'} as it is.</span>
    </DialogFrame>
  )
}

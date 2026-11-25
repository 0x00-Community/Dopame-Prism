import { useState } from 'react'
import { guarded } from '../../actions/internal.ts'
import { op } from '../../model/ops.ts'
import { useDoc } from '../../state/store.ts'
import { Dropdown, Field } from '../widgets/widgets.tsx'
import { close, useCancel } from './frame.tsx'

type Status = 'unknown' | 'copyrighted' | 'public'

export function FileInfoDialog() {
  const doc = useDoc()
  const info = doc?.snapshot.info ?? {}
  const [title, setTitle] = useState(info.title ?? '')
  const [author, setAuthor] = useState(info.author ?? '')
  const [description, setDescription] = useState(info.description ?? '')
  const [keywords, setKeywords] = useState((info.keywords ?? []).join('; '))
  const [status, setStatus] = useState<Status>(info.copyright_status ?? 'unknown')
  const [notice, setNotice] = useState(info.copyright_notice ?? '')
  const [url, setUrl] = useState(info.copyright_url ?? '')
  const ok = () => {
    close()
    if (!doc) return
    const next = {
      title: title.trim(),
      author: author.trim(),
      description: description.trim(),
      keywords: keywords
        .split(/[;,]/)
        .map((k) => k.trim())
        .filter(Boolean),
      copyright_status: status,
      copyright_notice: notice.trim(),
      copyright_url: url.trim(),
    }
    void guarded(() => doc.commit('File Info', [op('document.info.set', '', { info: next })]))
  }
  useCancel(close)
  const text = (label: string, value: string, set: (v: string) => void, placeholder = '') => (
    <Field label={label}>
      <input className="dialog-input file-info-input" aria-label={label.replace(':', '')} value={value} placeholder={placeholder} onChange={(e) => set(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
    </Field>
  )
  return (
    <div className="dialog-backdrop">
      <div className="dialog file-info">
        <div className="dialog-title">File Info — {doc?.snapshot.name ?? ''}</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Basic</span>
          {text('Document Title:', title, setTitle)}
          {text('Author:', author, setAuthor)}
          <Field label="Description:">
            <textarea className="dialog-input file-info-text" aria-label="Description" value={description} rows={3} onChange={(e) => setDescription(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
          </Field>
          {text('Keywords:', keywords, setKeywords, 'Separate keywords with ; or ,')}
          <span className="dialog-section">Copyright</span>
          <Field label="Copyright Status:">
            <Dropdown<Status>
              value={status}
              options={[
                { id: 'unknown', label: 'Unknown' },
                { id: 'copyrighted', label: 'Copyrighted' },
                { id: 'public', label: 'Public Domain' },
              ]}
              width={150}
              onChange={setStatus}
            />
          </Field>
          {text('Copyright Notice:', notice, setNotice)}
          {text('Copyright Info URL:', url, setUrl)}
          <span className="muted">Saved with the document and written to PSD files as XMP metadata.</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={close}>Cancel</button>
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

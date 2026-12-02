import * as actions from '../../../actions/index.ts'
import { useDoc } from '../../../state/store.ts'
import { Dropdown, Field } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

type Status = 'unknown' | 'copyrighted' | 'public'

export function FileInfoDialog() {
  const doc = useDoc()
  const info = doc?.snapshot.info ?? {}
  const keep = useDialogValues()
  const [title, setTitle] = keep(info.title ?? '')
  const [author, setAuthor] = keep(info.author ?? '')
  const [description, setDescription] = keep(info.description ?? '')
  const [keywords, setKeywords] = keep((info.keywords ?? []).join('; '))
  const [status, setStatus] = keep<Status>(info.copyright_status ?? 'unknown')
  const [notice, setNotice] = keep(info.copyright_notice ?? '')
  const [url, setUrl] = keep(info.copyright_url ?? '')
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
    actions.setFileInfo(next)
  }
  const text = (label: string, value: string, set: (v: string) => void, placeholder = '') => (
    <Field label={label}>
      <input className="dialog-input file-info-input" aria-label={label.replace(':', '')} value={value} placeholder={placeholder} onChange={(e) => set(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
    </Field>
  )
  return (
    <DialogFrame title={`File Info — ${doc?.snapshot.name ?? ''}`} className="file-info" body="dialog-body column adjust" buttons={{ ok }}>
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
    </DialogFrame>
  )
}

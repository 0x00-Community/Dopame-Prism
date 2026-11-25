import { useMemo, useState } from 'react'
import { applyDataSet, exportDataSets, parseCsv, saveVariables, savedVariables } from '../../actions/dataSets.ts'
import type { ExportFormat } from '../../model/types.ts'
import { useDoc } from '../../state/store.ts'
import { Check, Dropdown, Field } from '../widgets/widgets.tsx'
import { close, useCancel } from './frame.tsx'

export function VariablesDialog() {
  const doc = useDoc()
  const saved = doc ? savedVariables(doc) : null
  const layers = [...(doc?.layers ?? [])].reverse()
  const [text, setText] = useState<string[]>(saved?.vars.text.slice() ?? layers.filter((n) => n.text).map((n) => n.name))
  const [visibility, setVisibility] = useState<string[]>(saved?.vars.visibility.slice() ?? [])
  const [csv, setCsv] = useState(saved?.csv ?? '')
  const [index, setIndex] = useState(0)
  const [format, setFormat] = useState<ExportFormat>('png')
  const sets = useMemo(() => parseCsv(csv), [csv])
  const vars = { text, visibility }
  const names = [...text, ...visibility]
  const missing = names.filter((n) => !sets.headers.includes(n))
  const [nameColumn, setNameColumn] = useState<string>('')
  const toggle = (list: string[], set: (v: string[]) => void, name: string, on: boolean) => set(on ? [...list, name] : list.filter((n) => n !== name))
  const remember = () => doc && saveVariables(doc, vars, csv)
  useCancel(() => {
    remember()
    close()
  })
  if (!doc) return null
  const count = sets.rows.length
  const at = Math.min(index, Math.max(0, count - 1))
  const go = (i: number) => {
    const next = (i + count) % count
    setIndex(next)
    remember()
    void applyDataSet(doc, vars, sets, next)
  }
  return (
    <div className="dialog-backdrop">
      <div className="dialog variables">
        <div className="dialog-title">Variables — {doc.snapshot.name}</div>
        <div className="dialog-body column">
          <span className="dialog-section">Define</span>
          <div className="variables-list">
            {layers.map((n) => (
              <div key={n.id} className="variables-row">
                <span className="variables-name">{n.name}</span>
                {n.text ? <Check label="Text Replacement" checked={text.includes(n.name)} onChange={(on) => toggle(text, setText, n.name, on)} /> : <span />}
                <Check label="Visibility" checked={visibility.includes(n.name)} onChange={(on) => toggle(visibility, setVisibility, n.name, on)} />
              </div>
            ))}
          </div>
          <span className="dialog-section">Data Sets</span>
          <span className="muted">Paste CSV or tab-separated text; the first row names the variables{names.length ? ` (${names.join(', ')})` : ''}. Visibility values: true / false.</span>
          <textarea
            className="dialog-input variables-csv"
            aria-label="Data sets"
            rows={6}
            value={csv}
            onChange={(e) => setCsv(e.target.value)}
            onKeyDown={(e) => e.stopPropagation()}
            spellCheck={false}
          />
          <div className="variables-nav">
            <button disabled={count === 0} onPointerUp={() => go(at - 1)} aria-label="Previous data set">
              ◀
            </button>
            <span>{count === 0 ? 'No data sets' : `Data Set ${at + 1} of ${count}`}</span>
            <button disabled={count === 0} onPointerUp={() => go(at + 1)} aria-label="Next data set">
              ▶
            </button>
            <button disabled={count === 0} onPointerUp={() => go(at)}>
              Apply
            </button>
            {missing.length > 0 && count > 0 ? <span className="variables-warn">Not in the data: {missing.join(', ')}</span> : null}
          </div>
          <span className="dialog-section">Export Data Sets as Files</span>
          <div className="variables-nav">
            <Field label="Format:">
              <Dropdown<ExportFormat>
                value={format}
                options={[
                  { id: 'png', label: 'PNG' },
                  { id: 'jpeg', label: 'JPEG' },
                  { id: 'psd', label: 'PSD' },
                ]}
                width={90}
                onChange={setFormat}
              />
            </Field>
            <Field label="File names from:">
              <Dropdown<string> value={nameColumn} options={[{ id: '', label: 'Document name + number' }, ...sets.headers.map((h) => ({ id: h, label: h }))]} width={200} onChange={setNameColumn} />
            </Field>
          </div>
        </div>
        <div className="dialog-actions">
          <button
            className="primary"
            onPointerUp={() => {
              remember()
              close()
            }}
          >
            OK
          </button>
          <button
            disabled={count === 0}
            onPointerUp={() => {
              remember()
              close()
              void exportDataSets(doc, vars, sets, format, nameColumn || null)
            }}
          >
            Export…
          </button>
        </div>
      </div>
    </div>
  )
}

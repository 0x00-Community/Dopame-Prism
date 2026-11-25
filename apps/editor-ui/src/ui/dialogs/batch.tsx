import { useState } from 'react'
import { runBatch, type BatchOptions } from '../../actions/batch.ts'
import type { ExportFormat } from '../../model/types.ts'
import { useApp } from '../../state/store.ts'
import { Dropdown, Field, Slider } from '../widgets/widgets.tsx'
import { close, Radios, useCancel } from './frame.tsx'

type BatchFormat = ExportFormat | 'svg' | 'pdf'

const FORMATS: readonly { id: BatchFormat; label: string }[] = [
  { id: 'psd', label: 'Photoshop (PSD)' },
  { id: 'jpeg', label: 'JPEG' },
  { id: 'png', label: 'PNG' },
  { id: 'tiff', label: 'TIFF' },
  { id: 'bmp', label: 'BMP' },
  { id: 'gif', label: 'GIF' },
  { id: 'svg', label: 'SVG' },
  { id: 'pdf', label: 'Photoshop PDF' },
]

export function BatchDialog() {
  const sets = useApp((s) => s.macros)
  const selection = useApp((s) => s.macroSelection)
  const open = useApp((s) => s.docs.length)
  const [setId, setSetId] = useState(selection?.set ?? sets[0]?.id ?? '')
  const set = sets.find((s) => s.id === setId)
  const [macroId, setMacroId] = useState(selection?.macro ?? set?.macros[0]?.id ?? '')
  const macro = set?.macros.find((m) => m.id === macroId) ?? set?.macros[0]
  const [source, setSource] = useState<BatchOptions['source']>(open > 0 ? 'open' : 'files')
  const [destination, setDestination] = useState<BatchOptions['destination']>('folder')
  const [format, setFormat] = useState<BatchFormat>('jpeg')
  const [quality, setQuality] = useState(90)
  const [errors, setErrors] = useState<BatchOptions['errors']>('stop')
  const ready = !!set && !!macro && macro.steps.some((st) => st.enabled)
  const run = () => {
    if (!set || !macro || !ready) return
    close()
    void runBatch({ setId: set.id, macroId: macro.id, source, destination, format, quality, errors })
  }
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog batch">
        <div className="dialog-title">Batch</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Play</span>
          <Field label="Set:">
            <Dropdown<string>
              value={set?.id ?? ''}
              options={sets.map((s) => ({ id: s.id, label: s.name }))}
              width={200}
              onChange={(id) => {
                setSetId(id)
                setMacroId(sets.find((s) => s.id === id)?.macros[0]?.id ?? '')
              }}
            />
          </Field>
          <Field label="Action:">
            <Dropdown<string> value={macro?.id ?? ''} options={(set?.macros ?? []).map((m) => ({ id: m.id, label: `${m.name} (${m.steps.length})` }))} width={200} onChange={setMacroId} />
          </Field>
          <span className="dialog-section">Source</span>
          <Radios<BatchOptions['source']>
            value={source}
            options={[
              { id: 'open', label: `Opened Files (${open})`, disabled: open === 0 },
              { id: 'files', label: 'Files… (choose after Run)' },
            ]}
            onChange={setSource}
          />
          <span className="dialog-section">Destination</span>
          <Radios<BatchOptions['destination']>
            value={destination}
            options={[
              { id: 'none', label: 'None (leave the results open)' },
              { id: 'folder', label: 'Folder… (choose after Run)' },
            ]}
            onChange={setDestination}
          />
          {destination === 'folder' ? (
            <>
              <Field label="File Type:">
                <Dropdown<BatchFormat> value={format} options={FORMATS} width={200} onChange={setFormat} />
              </Field>
              {format === 'jpeg' || format === 'pdf' ? (
                <Field label="Quality:">
                  <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={150} />
                </Field>
              ) : null}
            </>
          ) : null}
          <span className="dialog-section">Errors</span>
          <Radios<BatchOptions['errors']>
            value={errors}
            options={[
              { id: 'stop', label: 'Stop for Errors' },
              { id: 'log', label: 'Log Errors and Continue' },
            ]}
            onChange={setErrors}
          />
          <span className="muted">
            {!set || !macro
              ? 'Record an action in the Actions panel first.'
              : destination === 'folder'
                ? 'Files opened by the batch are closed after saving; opened documents keep the result and stay open.'
                : 'Every image keeps the result and stays open.'}
          </span>
        </div>
        <div className="dialog-actions">
          <button className="primary" disabled={!ready} onPointerUp={run}>
            Run…
          </button>
          <button onPointerUp={close}>Cancel</button>
        </div>
      </div>
    </div>
  )
}

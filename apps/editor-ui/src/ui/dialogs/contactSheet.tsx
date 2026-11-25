import { useState } from 'react'
import { contactSheet, sheetCells, type ContactSheetOptions } from '../../actions/contactSheet.ts'
import { Check, Field, NumberField } from '../widgets/widgets.tsx'
import { close, Radios, useCancel } from './frame.tsx'

export function ContactSheetDialog() {
  const [o, setO] = useState<ContactSheetOptions>({ width: 2400, height: 3000, columns: 5, rows: 6, acrossFirst: true, spacing: 24, captions: true, fontSize: 36, flatten: true })
  const set = (patch: Partial<ContactSheetOptions>) => setO((v) => ({ ...v, ...patch }))
  const { cells, caption } = sheetCells(o)
  const cell = cells[0]!
  const ok = cell.w > 8 && cell.h - caption > 8
  const run = () => {
    if (!ok) return
    close()
    void contactSheet(o)
  }
  const scale = 150 / Math.max(o.width, o.height)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog contact-sheet">
        <div className="dialog-title">Contact Sheet II</div>
        <div className="contact-sheet-body">
          <div className="dialog-body column adjust">
            <span className="dialog-section">Source Images</span>
            <span className="muted">Choose the images after Run.</span>
            <span className="dialog-section">Document</span>
            <Field label="Width:">
              <NumberField label="Sheet width" value={o.width} min={64} max={30000} width={80} onChange={(width) => set({ width })} />
              <span className="muted">px</span>
            </Field>
            <Field label="Height:">
              <NumberField label="Sheet height" value={o.height} min={64} max={30000} width={80} onChange={(height) => set({ height })} />
              <span className="muted">px</span>
            </Field>
            <Check label="Flatten All Layers" checked={o.flatten} onChange={(flatten) => set({ flatten })} />
            <span className="dialog-section">Thumbnails</span>
            <Field label="Place:">
              <Radios<'across' | 'down'>
                value={o.acrossFirst ? 'across' : 'down'}
                options={[
                  { id: 'across', label: 'Across First' },
                  { id: 'down', label: 'Down First' },
                ]}
                onChange={(v) => set({ acrossFirst: v === 'across' })}
              />
            </Field>
            <Field label="Columns:">
              <NumberField label="Columns" value={o.columns} min={1} max={50} width={60} onChange={(columns) => set({ columns })} />
            </Field>
            <Field label="Rows:">
              <NumberField label="Rows" value={o.rows} min={1} max={50} width={60} onChange={(rows) => set({ rows })} />
            </Field>
            <Field label="Spacing:">
              <NumberField label="Spacing" value={o.spacing} min={0} max={1000} width={60} onChange={(spacing) => set({ spacing })} />
              <span className="muted">px</span>
            </Field>
            <Check label="Use Filename as Caption" checked={o.captions} onChange={(captions) => set({ captions })} />
            {o.captions ? (
              <Field label="Font Size:">
                <NumberField label="Caption size" value={o.fontSize} min={4} max={400} width={60} onChange={(fontSize) => set({ fontSize })} />
                <span className="muted">px</span>
              </Field>
            ) : null}
          </div>
          <div className="contact-sheet-preview" style={{ width: o.width * scale, height: o.height * scale }} aria-label="Layout preview">
            {cells.map((c, i) => (
              <span key={i} className="contact-sheet-cell" style={{ left: c.x * scale, top: c.y * scale, width: c.w * scale, height: (c.h - caption) * scale }}>
                {cells.length <= 60 ? i + 1 : ''}
              </span>
            ))}
          </div>
        </div>
        <div className="dialog-actions">
          <button className="primary" disabled={!ok} onPointerUp={run}>
            Run…
          </button>
          <button onPointerUp={close}>Cancel</button>
        </div>
      </div>
    </div>
  )
}

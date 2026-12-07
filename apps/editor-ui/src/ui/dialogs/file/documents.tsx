import * as actions from '../../../actions/index.ts'
import { discardJournals, recoverJournals, showRecoveryFiles } from '../../../actions/index.ts'
import { store, useApp } from '../../../state/store.ts'
import { BUILTIN_PROFILES } from '../../../model/colorProfile.ts'
import { damagedText } from '../../../model/journalHealth.ts'
import { formatLabel } from '../../../formats/fileNames.ts'
import { Dropdown, Field, NumberField } from '../../widgets/widgets.tsx'
import { DialogFrame } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

function CompatSection({ title, items }: { title: string; items: readonly string[] }) {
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

export function CompatDialog() {
  const compat = store.state.compat
  const ok = () => store.set({ dialog: null, compat: null })
  if (!compat) return null
  const { report } = compat
  const lead =
    compat.action === 'open'
      ? `“${compat.file}” uses features this editor does not support yet. It was opened with these changes:`
      : `Some parts of the document cannot be stored in the ${formatLabel(compat.format)} file “${compat.file}”:`
  return (
    <DialogFrame title={`${formatLabel(compat.format)} Compatibility`} buttons={{ ok, cancel: null }}>
      <span>{lead}</span>
      <CompatSection title="Changed" items={report.degraded} />
      <CompatSection title="Not kept" items={report.lost} />
      <CompatSection title="Kept" items={report.preserved} />
    </DialogFrame>
  )
}

export function RecoverDialog() {
  const journals = useApp((s) => s.journals)
  const kept = useApp((s) => s.keptFiles)
  const note = useApp((s) => s.journalNote)
  const close = () => store.set({ dialog: null, journals: [], journalNote: null, keptFiles: [] })
  const recover = () => {
    close()
    void recoverJournals(journals)
  }
  const discard = () => {
    close()
    void discardJournals(journals)
  }
  return (
    <DialogFrame title="Recover Documents" buttons={{
        ok: { label: 'Recover', run: recover },
        cancel: null,
        more: [{ label: 'Discard', run: discard }, ...(kept.length > 0 ? [{ label: 'Clean Up…', run: () => void showRecoveryFiles(true) }] : [])],
      }}
    >
      <span>These documents were open when the editor last stopped. Recover them to their last saved step?</span>
      <ul className="compat-list">
        {journals.map((j) => (
          <li key={j.journal_id}>
            {j.name || j.journal_id} · {j.width} × {j.height} · revision {j.revision} · {new Date(j.time_ms).toLocaleString()}
            {j.adopted ? ' · from an older version' : ''}
            {j.recoverable ? '' : ' · cannot be recovered (written by an older version)'}
            {j.damaged ? <div className="muted">{damagedText(j.name || j.journal_id, j.damaged, j.records)}</div> : null}
          </li>
        ))}
      </ul>
      <span className="muted">Undo history is not recovered.</span>
      {note ? <span className="muted">{note}</span> : null}
    </DialogFrame>
  )
}

const PRESETS: ReadonlyArray<{ label: string; w: number; h: number }> = [
  { label: 'Default Photoshop Size', w: 1920, h: 1080 },
  { label: 'Square 2048', w: 2048, h: 2048 },
  { label: '4K UHD', w: 3840, h: 2160 },
  { label: 'Large 4096', w: 4096, h: 4096 },
  { label: 'Small 800 × 600', w: 800, h: 600 },
]

export function NewDocumentDialog() {
  const keep = useDialogValues()
  const [name, setName] = keep(actions.nextUntitled())
  const [w, setW] = keep(1920)
  const [h, setH] = keep(1080)
  const [bg, setBg] = keep<'white' | 'transparent'>('white')
  const [profile, setProfile] = keep('srgb')
  return (
    <DialogFrame title="New Document" body="dialog-body" buttons={{ ok: { label: 'Create', run: () => void actions.newDocument(name, w, h, bg, profile), disabled: w < 1 || h < 1 || w > 8192 || h > 8192 }, cancel: { label: 'Close', run: () => store.set({ dialog: null }) } }}>
      <div className="preset-list">
        {PRESETS.map((p) => (
          <div
            key={p.label}
            className={p.w === w && p.h === h ? 'preset active' : 'preset'}
            onPointerUp={() => {
              setW(p.w)
              setH(p.h)
            }}
          >
            <span>{p.label}</span>
            <span className="muted">
              {p.w} × {p.h}
            </span>
          </div>
        ))}
      </div>
      <div className="dialog-form">
        <Field label="Name:">
          <input value={name} onChange={(e) => setName(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
        </Field>
        <Field label="Width:">
          <NumberField className="num" value={w} min={1} max={16384} live onChange={setW} />
          <span className="field-unit">px</span>
        </Field>
        <Field label="Height:">
          <NumberField className="num" value={h} min={1} max={16384} live onChange={setH} />
          <span className="field-unit">px</span>
        </Field>
        <Field label="Background:">
          <span className="segmented">
            <span className={bg === 'white' ? 'active' : ''} onPointerUp={() => setBg('white')}>
              White
            </span>
            <span className={bg === 'transparent' ? 'active' : ''} onPointerUp={() => setBg('transparent')}>
              Transparent
            </span>
          </span>
        </Field>
        <Field label="Color Profile:">
          <Dropdown<string>
            value={profile}
            options={[{ id: 'none', label: "Don't Color Manage" }, ...BUILTIN_PROFILES.map((p) => ({ id: p.key, label: p.name, group: 1 }))]}
            onChange={setProfile}
            width={220}
          />
        </Field>
      </div>
    </DialogFrame>
  )
}

export function AboutDialog() {
  const gpuAdapter = useApp((s) => s.gpuAdapter)
  const backend = useApp((s) => s.backend)
  return (
    <DialogFrame title="Dopame Prism" label="About Dopame Prism" buttons={{ ok: () => store.set({ dialog: null }), cancel: null }}>
      <span>Milestone 1 · ARCH-EDIT-001 v1.2.2</span>
      <span className="muted">GPU: {gpuAdapter ?? 'none'}</span>
      <span className="muted">Backend: {backend?.runtime ?? '—'}</span>
      <span className="muted">Worker: {backend?.worker ?? '—'}</span>
      <span className="muted">Agent gateway: entry kept, disabled (OS agent interface not exposed)</span>
    </DialogFrame>
  )
}

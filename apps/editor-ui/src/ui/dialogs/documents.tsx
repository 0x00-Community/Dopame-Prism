import { useEffect, useRef, useState } from 'react'
import * as actions from '../../core/actions.ts'
import { discardJournals, recoverJournals } from '../../core/recovery.ts'
import { store, useApp } from '../../core/store.ts'
import { BUILTIN_PROFILES } from '../../core/colorProfile.ts'
import { Dropdown, Field } from '../widgets.tsx'
import { useEnter } from './frame.tsx'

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
  useEnter(ok)
  if (!compat) return null
  const { report } = compat
  const lead =
    compat.action === 'open'
      ? `“${compat.file}” uses features this editor does not support yet. It was opened with these changes:`
      : `Some parts of the document cannot be stored in “${compat.file}”:`
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">PSD Compatibility</div>
        <div className="dialog-body column">
          <span>{lead}</span>
          <CompatSection title="Changed" items={report.degraded} />
          <CompatSection title="Not kept" items={report.lost} />
          <CompatSection title="Kept" items={report.preserved} />
        </div>
        <div className="dialog-actions">
          <button className="primary" onPointerUp={ok}>
            OK
          </button>
        </div>
      </div>
    </div>
  )
}

export function RecoverDialog() {
  const journals = store.state.journals
  const close = () => store.set({ dialog: null, journals: [] })
  const recover = () => {
    close()
    void recoverJournals(journals)
  }
  const discard = () => {
    close()
    void discardJournals(journals)
  }
  useEnter(recover)
  return (
    <div className="dialog-backdrop">
      <div className="dialog medium">
        <div className="dialog-title">Recover Documents</div>
        <div className="dialog-body column">
          <span>These documents were open when the editor last stopped. Recover them to their last saved step?</span>
          <ul className="compat-list">
            {journals.map((j) => (
              <li key={j.journal_id}>
                {j.name} · {j.width} × {j.height} · step {j.revision} · {new Date(j.time_ms).toLocaleString()}
                {j.recoverable ? '' : ' · cannot be recovered (written by an older version)'}
              </li>
            ))}
          </ul>
          <span className="muted">Undo history is not recovered.</span>
        </div>
        <div className="dialog-actions">
          <button onPointerUp={discard}>Discard</button>
          <button className="primary" onPointerUp={recover}>
            Recover
          </button>
        </div>
      </div>
    </div>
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
  const [name, setName] = useState(actions.nextUntitled())
  const [w, setW] = useState(1920)
  const [h, setH] = useState(1080)
  const [bg, setBg] = useState<'white' | 'transparent'>('white')
  const [profile, setProfile] = useState('srgb')
  const latest = useRef({ name, w, h, bg, profile })
  latest.current = { name, w, h, bg, profile }
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key !== 'Enter') return
      const v = latest.current
      if (v.w < 1 || v.h < 1 || v.w > 8192 || v.h > 8192) return
      e.preventDefault()
      void actions.newDocument(v.name, v.w, v.h, v.bg, v.profile)
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [])
  return (
    <div className="dialog-backdrop">
      <div className="dialog">
        <div className="dialog-title">New Document</div>
        <div className="dialog-body">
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
              <input className="num" value={String(w)} onChange={(e) => setW(Number(e.target.value.replace(/\D/g, '')) || 0)} onKeyDown={(e) => e.stopPropagation()} />
              <span className="field-unit">px</span>
            </Field>
            <Field label="Height:">
              <input className="num" value={String(h)} onChange={(e) => setH(Number(e.target.value.replace(/\D/g, '')) || 0)} onKeyDown={(e) => e.stopPropagation()} />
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
        </div>
        <div className="dialog-actions">
          <button onPointerUp={() => store.set({ dialog: null })}>Close</button>
          <button className="primary" disabled={w < 1 || h < 1 || w > 8192 || h > 8192} onPointerUp={() => void actions.newDocument(name, w, h, bg, profile)}>
            Create
          </button>
        </div>
      </div>
    </div>
  )
}

export function AboutDialog() {
  const gpuAdapter = useApp((s) => s.gpuAdapter)
  const backend = useApp((s) => s.backend)
  return (
    <div className="dialog-backdrop" onPointerUp={() => store.set({ dialog: null })}>
      <div className="dialog small">
        <div className="dialog-title">Dopame PS</div>
        <div className="dialog-body column">
          <span>Milestone 1 · ARCH-EDIT-001 v1.2.2</span>
          <span className="muted">GPU: {gpuAdapter ?? 'none'}</span>
          <span className="muted">Backend: {backend?.runtime ?? '—'}</span>
          <span className="muted">Worker: {backend?.worker ?? '—'}</span>
          <span className="muted">Agent gateway: entry kept, disabled (OS agent interface not exposed)</span>
        </div>
      </div>
    </div>
  )
}

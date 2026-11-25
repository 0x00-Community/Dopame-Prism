import { useState } from 'react'
import { savePrefs, type Preferences } from '../../platform/prefs.ts'
import { store, useApp } from '../../state/store.ts'
import { Check, Field } from '../widgets/widgets.tsx'
import { Radios, close, useCancel, useEnter } from './frame.tsx'

const POLICIES: readonly { id: Preferences['rgbPolicy']; label: string }[] = [
  { id: 'off', label: 'Off' },
  { id: 'preserve', label: 'Preserve Embedded Profiles' },
  { id: 'convert', label: 'Convert to Working RGB' },
]

const NOTES: Readonly<Record<Preferences['rgbPolicy'], string>> = {
  off: 'Embedded profiles that differ from the working space are discarded; the numbers in the file are used as they are.',
  preserve: 'Documents keep their embedded profile and are displayed through it.',
  convert: 'Documents with another profile are converted to sRGB IEC61966-2.1 when they are opened.',
}

export function ColorSettingsDialog() {
  const prefs = useApp((s) => s.prefs)
  const [policy, setPolicy] = useState(prefs.rgbPolicy)
  const [ask, setAsk] = useState(prefs.askMismatch)
  const ok = () => {
    const next: Preferences = { ...store.state.prefs, rgbPolicy: policy, askMismatch: ask }
    savePrefs(next)
    store.set({ prefs: next, dialog: null })
  }
  useEnter(ok)
  useCancel(close)
  return (
    <div className="dialog-backdrop">
      <div className="dialog small">
        <div className="dialog-title">Color Settings</div>
        <div className="dialog-body column adjust">
          <span className="dialog-section">Working Spaces</span>
          <Field label="RGB:">
            <span className="field-static">sRGB IEC61966-2.1</span>
          </Field>
          <span className="dialog-section">Color Management Policies</span>
          <Field label="RGB:">
            <Radios<Preferences['rgbPolicy']> value={policy} options={POLICIES} onChange={setPolicy} />
          </Field>
          <Field label="Profile Mismatches:">
            <Check label="Ask When Opening" checked={ask} onChange={setAsk} />
          </Field>
          <Field label="Missing Profiles:">
            <span className="field-static">Assume the working space (sRGB)</span>
          </Field>
          <span className="muted">{NOTES[policy]}{ask ? ' When a file has another profile you are asked, with this choice preselected.' : ''}</span>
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

import { savePrefs, type Preferences } from '../../../platform/prefs.ts'
import { store, useApp } from '../../../state/store.ts'
import { Check, Field } from '../../widgets/widgets.tsx'
import { DialogFrame, Radios } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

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
  const keep = useDialogValues()
  const [policy, setPolicy] = keep(prefs.rgbPolicy)
  const [ask, setAsk] = keep(prefs.askMismatch)
  const ok = () => {
    const next: Preferences = { ...store.state.prefs, rgbPolicy: policy, askMismatch: ask }
    savePrefs(next)
    store.set({ prefs: next, dialog: null })
  }
  return (
    <DialogFrame title="Color Settings" body="dialog-body column adjust" buttons={{ ok }}>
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
    </DialogFrame>
  )
}
